/************************************************* *
** Copyright(c) 2021 -- Camshaft Software PTY LTD
** All Rights Reserved
************************************************** */

#include "stdafx.h"
#include <unordered_map>
#include "Version.h"
#include <Shlobj.h>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <set>
#include <map>
#include <functional>
#include <tuple>
#include <cmath>
#include <cstdarg>
#include <cstdio>


size_t FindDirDelimiter(std::wstring dir, size_t start)
{
	size_t slashPos = dir.find(L"\\", start);

	if (slashPos == std::wstring::npos)
	{
		return dir.find(L"/", start);
	}

	return slashPos;
}




//Automation hands the plugin wide strings; the files it writes are UTF-8
static std::string ToUtf8(const std::wstring& text)
{
	if (text.empty())
	{
		return std::string();
	}

	int required = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);

	if (required <= 0)
	{
		return std::string();
	}

	std::string out;
	out.resize((size_t)required);

	WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), &out[0], required, nullptr, nullptr);

	return out;
}


//THE OTHER DIRECTION, for text that arrives as UTF-8 - libraryfolders.vdf above all.
//
//It used to be widened with std::wstring(s.begin(), s.end()), which copies one BYTE into each
//wide character. That is only right for ASCII. A Steam library under a user name like Jorg
//with an umlaut is two UTF-8 bytes for that one letter, and with MSVC's signed char both
//sign-extend - so the path came out as junk, no library matched, and the exporter could not
//find Assetto Corsa at all. Nothing said so: the donor sound bank and the driver pose simply
//went missing from the car.
static std::wstring FromUtf8(const std::string& text)
{
	if (text.empty())
	{
		return std::wstring();
	}

	int required = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);

	if (required <= 0)
	{
		return std::wstring();
	}

	std::wstring out;
	out.resize((size_t)required);

	MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), &out[0], required);

	return out;
}


//FORMATTING WITH NO FIXED BUFFER, because sprintf_s into one can END THE PROCESS.
//
//sprintf_s does not truncate text that is too long for its buffer. It calls the CRT's
//invalid-parameter handler, and the default handler terminates - and the process here is
//Automation itself, mid-export, with no message and nothing written. Every call that carried a
//name from the car was one long enough name away from that: fixture part names went into 96
//bytes while the fixture prefix alone can reach 94, a material name into a 160-byte report
//line, and the donor car typed into the export dialog into 256.
//
//Truncating instead would be no fix for the half of them that build ini sections: cutting a
//NAME= line short also cuts the \r\n\r\n after it, so the next section header lands on the
//same line and the file is broken rather than the export. So these measure first and then
//write exactly that much.
//
//Calls whose every %s is a string literal or a fixed table cannot overflow, and were left alone.
static std::string Format(const char* format, ...)
{
	va_list args;

	va_start(args, format);
	const int length = _vscprintf(format, args);
	va_end(args);

	if (length <= 0)
	{
		return std::string();
	}

	std::string out((size_t)length + 1, '\0');

	va_start(args, format);
	vsnprintf_s(&out[0], out.size(), _TRUNCATE, format, args);
	va_end(args);

	out.resize((size_t)length);
	return out;
}

static std::wstring FormatW(const wchar_t* format, ...)
{
	va_list args;

	va_start(args, format);
	const int length = _vscwprintf(format, args);
	va_end(args);

	if (length <= 0)
	{
		return std::wstring();
	}

	std::wstring out((size_t)length + 1, L'\0');

	va_start(args, format);
	_vsnwprintf_s(&out[0], out.size(), _TRUNCATE, format, args);
	va_end(args);

	out.resize((size_t)length);
	return out;
}


AuExpManager* AuExpManager::s_Instance = nullptr;

AuExpManager::AuExpManager()
{
	//No car names a prop until the script says so.
	for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
	{
		m_PropMesh[p] = -1;
		m_PropAxis[p] = 3;
		m_PropMirror[p] = false;
	}

}

//THE CAR'S FOLDER NAME, from the Folder Name setting or the car name. One function because two
//places need the same answer: the export itself, and GetDialogData asking beforehand whether
//that folder already exists. If they ever disagreed, the overwrite warning would be about a
//different folder from the one written.
std::wstring AuExpManager::FolderNameFor(const AuCarExpCarData* carData)
{
	std::wstring folderName;

	//GetStringData indexes an unchecked array
	if (carData->GetStringDataCount() >= ExporterStringData_Count)
	{
		folderName = carData->GetStringData(ExporterStringData_FolderName)->Value;
	}

	//The car name is the fallback, but it holds only the platform and trim - the company
	//name reaches a plugin solely through a [PlayerName] wildcard in the settings above
	if (folderName.empty())
	{
		folderName = carData->GetCarName();
	}

	for (size_t i = 0; i < folderName.size(); i++)
	{
		if (folderName[i] < 0x20 || wcschr(L"\\/:*?\"<>|", folderName[i]) != nullptr)
		{
			folderName[i] = L'_';
		}
	}

	//NO SPACE OR DOT AT EITHER END. Windows drops trailing ones when it creates the folder, but
	//this string keeps them - so every later path ran through a folder that does not exist,
	//and the sound bank was named for a car ID AC would never ask for. A trim named "Sport "
	//or a [TrimName] wildcard on an empty trim was enough. Accented and non-Latin letters are
	//left alone: every file call here is wide, and the text files are written as UTF-8.
	const size_t first = folderName.find_first_not_of(L" .");
	const size_t last = folderName.find_last_not_of(L" .");

	return first == std::wstring::npos ? std::wstring(L"Automation car")
		: folderName.substr(first, last - first + 1);
}

AuCarExpErrorCode AuExpManager::Init(const AuCarExpCarData* carData)
{
	
	GetExportDirectory(m_ExportDirectory);

	//A new export starts with no image failures carried over from the last one
	AuExpImage::ClearFailures();

	m_CarName = carData->GetCarName();

	//GetStringData indexes an unchecked array, so make sure Automation actually gave us
	//every field we asked for before touching any of them
	if (carData->GetStringDataCount() >= ExporterStringData_Count)
	{
		m_Brand = carData->GetStringData(ExporterStringData_Brand)->Value;

		//Anything that is not a number - "auto", blank, a typo - leaves this at zero and the
		//Lua's own figure stands. Clamped to what AC content actually uses: a kart is 100 and
		//nothing sensible is past 540, so a stray 4000 cannot make the car undriveable.
		{
			const wchar_t* donor = carData->GetStringData(ExporterStringData_SoundDonor)->Value;

			if (donor != nullptr && donor[0] != L'\0' && _wcsicmp(donor, L"auto") != 0)
			{
				m_SoundDonorAsked = donor;
			}

			//LITRES. Banded rather than trusted: the fleet runs 1 to 220, so anything outside
			//a generous 1..500 is a typo or an empty box and keeps the default.
			const wchar_t* tank = carData->GetStringData(ExporterStringData_FuelTank)->Value;
			const float litres = tank ? (float)_wtof(tank) : 0.0f;

			if (litres >= 1.0f && litres <= 500.0f)
			{
				m_FuelTankLitres = litres;
			}

			const wchar_t* typed = carData->GetStringData(ExporterStringData_SteerLock)->Value;
			const float asked = typed ? (float)_wtof(typed) : 0.0f;

			if (asked >= 60.0f && asked <= 540.0f)
			{
				m_SteerLock = asked;
			}

			//Millimetres, and an explicit 0 turns the simplification off. _wtof reads a
			//word as 0 just as it reads "0" as 0, so a leading digit is what separates
			//"the user asked for none" from "the user typed something we cannot parse" -
			//and the second must keep the default rather than silently disable the pass.
			const wchar_t* detail = carData->GetStringData(ExporterStringData_MeshDetail)->Value;

			if (detail != nullptr && detail[0] != L'\0')
			{
				const float mm = (float)_wtof(detail);

				if (mm >= 0.05f && mm <= 20.0f)
				{
					m_MeshDetail = mm * 0.001f;

					//A TRAILING `!` MEANS "EVERYTHING", including the fixtures whose detail is
					//the point. Carried on this field because the SDK's string slots are fixed
					//and there is no spare one to put a checkbox in.
					for (const wchar_t* c = detail; *c != 0; c++)
					{
						if (*c == L'!')
						{
							m_SimplifyAll = true;
						}
					}
				}
				else if (detail[0] == L'0')
				{
					m_MeshDetail = 0.0f;
				}
			}
		}
	}

	//Same guard for the checkboxes. Left at their defaults if Automation hands over fewer
	//than we asked for, which keeps the hidden meshes out rather than dumping them in.
	if (carData->GetBoolDataCount() >= ExporterBoolData_Count)
	{
		m_ExportWheels  = carData->GetBoolData(ExporterBoolData_Wheels)->Value;
		m_ExportEngine  = carData->GetBoolData(ExporterBoolData_Engine)->Value;
		m_ExportExhaust = carData->GetBoolData(ExporterBoolData_Exhaust)->Value;
		m_ExportBenchmarkTyre = carData->GetBoolData(ExporterBoolData_BenchmarkTyre)->Value;
		m_ExportChassis = carData->GetBoolData(ExporterBoolData_Chassis)->Value;
		m_ExportTwoSided = carData->GetBoolData(ExporterBoolData_TwoSided)->Value;
		m_ExportFloorPan = carData->GetBoolData(ExporterBoolData_FloorPan)->Value;
		m_ExportBrakes = carData->GetBoolData(ExporterBoolData_Brakes)->Value;
		m_ExportSuspension = carData->GetBoolData(ExporterBoolData_Suspension)->Value;
		m_ExportDriver = carData->GetBoolData(ExporterBoolData_Driver)->Value;
		m_BakeVertexAO = carData->GetBoolData(ExporterBoolData_VertexAO)->Value;
		m_MetalInPaintShop = carData->GetBoolData(ExporterBoolData_MetalInPaintShop)->Value;
	}

	m_HighResolution = carData->IsHighResolution();

	m_ExportDirectory += L"\\";
	m_ExportDirectory += FolderNameFor(carData);

	//ensure target directory exists:
	DWORD att = GetFileAttributes(m_ExportDirectory.c_str());

	if (att == INVALID_FILE_ATTRIBUTES)
	{
		//create directory, one level at a time:
		size_t slashPos = FindDirDelimiter(m_ExportDirectory, 0);
		size_t offset = 0;

		while (slashPos != std::wstring::npos)
		{
			CreateDirectory(m_ExportDirectory.substr(offset, slashPos - offset).c_str(), nullptr);
			slashPos = FindDirDelimiter(m_ExportDirectory, slashPos + 1);
		}

		//last one:
		CreateDirectory(m_ExportDirectory.c_str(), nullptr);

		att = GetFileAttributes(m_ExportDirectory.c_str());
	}

	if (att != INVALID_FILE_ATTRIBUTES && att & FILE_ATTRIBUTE_DIRECTORY)
	{
		//directory exists, all good to go:
		return AuCarExpErrorCode_Success;
	}
	else
	{
		std::wstring error = L"Could not create directory: ";
		error += m_ExportDirectory;

		//KEPT AS A DIALOG, unlike the image writers. This fires once, at the very start, on
		//a failure that ends the export anyway - and it is the only place the path that could
		//not be created is ever shown, since the error code Automation receives carries none.
		//But with no owner window it could open BEHIND Automation and leave the game looking
		//hung, so it is forced to the front.
		MessageBox(nullptr, error.c_str(), TEXT("Error creating directory"),
			MB_OK | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND);

		return AuCarExpErrorCode_CouldNotObtainOutputPathFatal;
	}
}


void AuExpManager::AddImage(const AuCarExpTexture* texture)
{
	if (!texture)
	{
		return;
	}

	//only add unique textures
	for (unsigned int i = 0; i < m_AllImages.size(); i++)
	{
		if (m_AllImages[i] == texture)
		{
			return;
		}
	}

	m_AllImages.push_back(texture);
}

void AuExpManager::SaveImages()
{
	for (unsigned int i = 0; i < m_AllImages.size(); i++)
	{
		AuExpImage::SaveImageFile(m_AllImages[i], m_ExportDirectory.c_str());
	}

	if (m_PreviewImage)
	{
		const std::wstring uiDirectory = m_ExportDirectory + L"\\ui";
		const std::wstring skinDirectory = m_ExportDirectory + L"\\skins\\default";

		CreateDirectory(uiDirectory.c_str(), nullptr);
		CreateDirectory((m_ExportDirectory + L"\\skins").c_str(), nullptr);
		CreateDirectory(skinDirectory.c_str(), nullptr);

		//The car thumbnail in AC's selection screen comes from the SKIN, not from ui\.
		//Writing only ui\preview.jpg leaves the list showing nothing, which is what the
		//first export did. Content Manager does read the ui\ copy in places, so both go out.
		AuExpImage::SavePreviewFile(m_PreviewImage, (skinDirectory + L"\\preview.jpg").c_str());
		AuExpImage::SavePreviewFile(m_PreviewImage, (uiDirectory + L"\\preview.jpg").c_str());

		AuExpImage::SaveLiveryFile(m_PreviewImage, (skinDirectory + L"\\livery.png").c_str());

		//Automation ships no marque artwork, so the badge is drawn from the car's colour
		//and the manufacturer's initials
		AuExpImage::SaveBadgeFile(m_PreviewImage, (uiDirectory + L"\\badge.png").c_str(),
			m_Brand.c_str());

		//The logo AC shows beside the car name is the badge again, in the car's root
		AuExpImage::SaveBadgeFile(m_PreviewImage, (m_ExportDirectory + L"\\logo.png").c_str(),
			m_Brand.c_str());
	}
}


//Reads the little INI the Lua hands over with the wheel sizes and axle positions. Plain
//KEY=VALUE, one per line; anything unrecognised is ignored so adding a field later
//cannot break an older DLL.
void AuExpManager::ReadGeometry(const std::string& text)
{
	size_t pos = 0;

	while (pos < text.size())
	{
		size_t end = text.find('\n', pos);

		if (end == std::string::npos)
		{
			end = text.size();
		}

		std::string line = text.substr(pos, end - pos);
		pos = end + 1;

		const size_t equals = line.find('=');

		if (equals == std::string::npos)
		{
			continue;
		}

		const std::string key = line.substr(0, equals);
		const float value = (float)atof(line.substr(equals + 1).c_str());

		//THE NAMED PROPS FIRST, and by table rather than by another dozen branches in the
		//chain below. Done before it, not spliced into the middle of it: an `else` dropped
		//between two `else if`s breaks the rest of the chain, which is what happened here.
		bool handledProp = false;

		for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
		{
			if (key == AuExpKn5::PropSlots[p].key)
			{
				m_PropMesh[p] = (int)value;
				handledProp = true;
				break;
			}

			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_AXIS")
			{
				m_PropAxis[p] = (int)value;
				m_Geometry.propAxis[p] = (int)value;
				handledProp = true;
				break;
			}

			//HOW FAR IT TRAVELS. The marker states it in degrees and the Lua passes it through
			//unchanged; the writer turns it into keyframes. Only the animated wing sends one.
			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_SWING")
			{
				m_Geometry.propSwing[p] = value;
				handledProp = true;
				break;
			}

			//HOW FAR THE PARKING BRAKE MOVES THIS ONE, in degrees at a fully pulled lever.
			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_TURN")
			{
				m_Geometry.propHandbrakeTurn[p] = value;
				handledProp = true;
				break;
			}

			//AND HOW FAR IT SLIDES while it turns, in metres and signed - positive is outward
			//along the panel's face, in the part's own turning frame. A plug door does both.
			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_SLIDE")
			{
				m_Geometry.propHandbrakeSlide[p] = value;
				handledProp = true;
				break;
			}

			//Where the resting pose falls along the animation, 0..1. Sent with the swing and by
			//the same writer, so the two cannot disagree about which frame means "at rest".
			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_REST")
			{
				m_Geometry.propRest[p] = value;
				handledProp = true;
				break;
			}

			//The fixture's rotation, for a needle on a dial that is not square to the car
			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_RX"
				|| key == std::string(AuExpKn5::PropSlots[p].key) + "_RY"
				|| key == std::string(AuExpKn5::PropSlots[p].key) + "_RZ")
			{
				m_Geometry.propRot[p][key[key.size() - 1] - 'X'] = value;
				handledProp = true;
				break;
			}

			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_MIRROR")
			{
				m_PropMirror[p] = value > 0.5f;
				handledProp = true;
				break;
			}

			//The fixture's own placement, which is the point it turns about.
			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_PX")
			{
				m_Geometry.propPivotX[p] = value;
				m_Geometry.propPivotKnown[p] = true;
				handledProp = true;
				break;
			}

			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_PY")
			{
				m_Geometry.propPivotY[p] = value;
				handledProp = true;
				break;
			}

			if (key == std::string(AuExpKn5::PropSlots[p].key) + "_PZ")
			{
				m_Geometry.propPivotZ[p] = value;
				handledProp = true;
				break;
			}
		}

		if (handledProp)
		{
			continue;
		}

		//`INFO_FIXTURE_<n>` - one per fixture the car painted `AC_INFO`, as a list position.
		if (key.compare(0, 13, "INFO_FIXTURE_") == 0)
		{
			if (value > 0.5f)
			{
				m_InfoPositions.insert((int)value);
			}

			continue;
		}

		//`PAINT_FLAKE_<RRGGBB>` - how much flake the paint of that colour carries. The hex is the
		//tint its materials arrive wearing, which is the only thing both sides can see.
		if (key.compare(0, 12, "PAINT_FLAKE_") == 0 && key.size() == 18)
		{
			const unsigned int rgb = (unsigned int)strtoul(key.substr(12).c_str(), nullptr, 16);

			if (value > 0.0f)
			{
				m_PaintFlakes[rgb] = value;
			}

			continue;
		}

		//`PAINT_SHINE_<RRGGBB>` and `PAINT_ROUGH_<RRGGBB>` - Automation's own gloss numbers for
		//the paint of that colour. Same join as the flake above: the tint is all both sides see.
		if ((key.compare(0, 12, "PAINT_SHINE_") == 0 || key.compare(0, 12, "PAINT_ROUGH_") == 0)
			&& key.size() == 18)
		{
			const unsigned int rgb = (unsigned int)strtoul(key.substr(12).c_str(), nullptr, 16);

			if (value >= 0.0f)
			{
				if (key[6] == 'S')
				{
					m_PaintShine[rgb] = value;
				}
				else
				{
					m_PaintRough[rgb] = value;
				}
			}

			continue;
		}

		//`FREE_FIXTURE_<n>` - one per fixture placed freely in 3D, as a list position.
		if (key.compare(0, 13, "FREE_FIXTURE_") == 0)
		{
			if (value > 0.5f)
			{
				m_FreePositions.insert((int)value);
			}

			continue;
		}

		//`MIRROR_FIXTURE_<n>` - one per fixture the car painted `AC_MIRROR`, as a list position.
		if (key.compare(0, 15, "MIRROR_FIXTURE_") == 0)
		{
			if (value > 0.5f)
			{
				m_MirrorPositions.insert((int)value);
			}

			continue;
		}

		//AC'S LITRES PER REAL ONE. The script knows what the car burns and this side knows how
		//big the tank was typed, so the conversion between them travels over this channel.
		//Banded because it multiplies the tank: the fuels Automation offers run from compressed
		//gas to nitromethane, and anything outside that is a fault rather than a fuel.
		if (key == "FUEL_VOLUME_SCALE")
		{
			if (value >= 0.1f && value <= 3.0f)
			{
				m_FuelVolumeScale = value;
			}

			continue;
		}

		if (key == "ELECTRIC")                m_IsElectric = value > 0.5f;
		else if (key == "STEER_MESH")         m_SteerMeshIndex = (int)value;
		else if (key == "STEER_SIGN")         m_Geometry.steerSign = (value < 0) ? -1 : 1;
		else if (key == "STEER_AXIS")         m_Geometry.steerAxis = (int)value;
		else if (key == "STEER_PX")           { m_Geometry.steerPivotX = value;
		                                        m_Geometry.steerPivotKnown = true; }
		else if (key == "STEER_PY")           m_Geometry.steerPivotY = value;
		else if (key == "STEER_PZ")           m_Geometry.steerPivotZ = value;
		else if (key == "STEER_RAKE")         m_Geometry.steerRake = value;
		else if (key == "WHEEL_RADIUS_FRONT") m_Geometry.wheelRadiusFront = value;
		else if (key == "WHEEL_RADIUS_REAR")  m_Geometry.wheelRadiusRear = value;
		else if (key == "TYRE_WIDTH_FRONT")   m_Geometry.tyreWidthFront = value;
		else if (key == "TYRE_WIDTH_REAR")    m_Geometry.tyreWidthRear = value;
		else if (key == "TRACK_FRONT")        m_Geometry.trackFront = value;
		else if (key == "TRACK_REAR")         m_Geometry.trackRear = value;
		else if (key == "PLANE_EXPECT_FRONT") m_Geometry.planeExpectFront = value;
		else if (key == "PLANE_EXPECT_REAR")  m_Geometry.planeExpectRear = value;
		else if (key == "AXLE_FRONT")         m_Geometry.axleFront = value;
		else if (key == "AXLE_REAR")          m_Geometry.axleRear = value;
		else if (key == "CG_HEIGHT")          m_Geometry.cgHeight = value;
		else if (key == "RIDE_HEIGHT")        m_Geometry.rideHeight = value;
		else if (key == "WHEELBASE")          m_Geometry.wheelbase = value;
		else if (key == "CAR_HEIGHT")         m_Geometry.carHeight = value;
		else if (key == "RAKE_FRONT")         m_RakeFront = value;
		else if (key == "RAKE_REAR")          m_RakeRear = value;
		else if (key == "RAKE_OFFSET")        m_RakeSliderHeight = value;
	}
}

//Finds the ground in Automation's model space by measuring a tyre.
//
//The body's height above the ground cannot be read off the body itself - its lowest point
//is whatever bodywork happens to hang lowest, and two attempts at inferring the datum from
//it (assume ground, then assume bottom-of-body) both came out wrong. A tyre has no such
//ambiguity: it touches the road, so its lowest vertex is the contact patch and therefore
//the ground. The front pair is measured because it arrives first.
void AuExpManager::MeasureTyre(const AuCarExpMesh* mesh, float tyreDiameter, bool isFront)
{
	if (!mesh || !isFront || m_TyreMeasured)
	{
		return;
	}

	const float SCALE = 0.01f;

	const AuCarExpVector tyreMin = mesh->GetMin();
	const AuCarExpVector tyreMax = mesh->GetMax();

	m_TyreMinY = tyreMin.y * SCALE;
	m_TyreMaxY = tyreMax.y * SCALE;
	m_TyreDiameter = tyreDiameter * SCALE;
	m_TyreMeasured = true;
}

//How a placement matrix is read. Which of these Automation means is not documented, and
//guessing cost three rounds, so PlaceFixtures decides it by fitting the result to the body.
enum PlacementReading
{
	//Row-vector, row-major: basis in rows 0..2, translation in row 3. What UE4's FMatrix
	//uses, so the obvious first guess.
	Placement_RowVector = 0,

	//Same translation, but the basis read down the columns instead - a transposed
	//rotation. Leaves position and scale right and the orientation wrong, which is
	//exactly the symptom that prompted this.
	Placement_Transposed,

	//Translation only, for the case where the parts arrive already oriented
	Placement_TranslationOnly,

	//The two above again, but with the basis applied in UE4's axes rather than the ones
	//the vertices arrive in. Automation is a UE4 game, where X is forward, Y is right and
	//Z is up, while the vertex data comes through Y-up and Z-forward. If the SDK converts
	//the positions but leaves the matrix in engine axes, a rotation comes out flipped
	//about the lateral axis - upside down and backwards, which is how the rear wing landed.
	Placement_RowVectorEngineAxes,
	Placement_TransposedEngineAxes,

	Placement_Count
};

//AC-style axes to UE4's and back: UE4 X forward is AC Z, UE4 Y right is AC X, UE4 Z up is AC Y
static void ToEngineAxes(float& x, float& y, float& z)
{
	const float ex = z, ey = x, ez = y;
	x = ex; y = ey; z = ez;
}

static void FromEngineAxes(float& x, float& y, float& z)
{
	const float ax = y, ay = z, az = x;
	x = ax; y = ay; z = az;
}

static void ReadTranslation(const float* m, float& tx, float& ty, float& tz)
{
	//Row-vector puts it at 12..14 and leaves 3, 7 and 11 zero; column-vector is the other
	//way round. Read from whichever corner actually holds numbers.
	const bool rowVector =
		(fabsf(m[3]) + fabsf(m[7]) + fabsf(m[11])) <=
		(fabsf(m[12]) + fabsf(m[13]) + fabsf(m[14]));

	tx = rowVector ? m[12] : m[3];
	ty = rowVector ? m[13] : m[7];
	tz = rowVector ? m[14] : m[11];
}

//mirrorX reflects the part across the car's centreline AFTER rotating it but BEFORE
//moving it into place, which is what a mirrored fixture actually is. Automation mirrors
//the POSITION of a mirrored fixture but not its orientation - the BeamNG exporter has to
//hand its own DLL a list of which fixtures are mirrored for the same reason - and with the
//rotation finally being read correctly, that left one headlight right and the other spun
//the wrong way round.
static void Place(const float* m, PlacementReading reading, bool mirrorX, float& x, float& y, float& z)
{
	float tx, ty, tz;
	ReadTranslation(m, tx, ty, tz);

	float ox = x, oy = y, oz = z;

	const bool engineAxes = (reading == Placement_RowVectorEngineAxes)
		|| (reading == Placement_TransposedEngineAxes);

	const bool transposed = (reading == Placement_Transposed)
		|| (reading == Placement_TransposedEngineAxes);

	if (reading != Placement_TranslationOnly)
	{
		if (engineAxes)
		{
			ToEngineAxes(ox, oy, oz);
		}

		const float ix = ox, iy = oy, iz = oz;

		if (transposed)
		{
			ox = ix * m[0] + iy * m[1] + iz * m[2];
			oy = ix * m[4] + iy * m[5] + iz * m[6];
			oz = ix * m[8] + iy * m[9] + iz * m[10];
		}
		else
		{
			ox = ix * m[0] + iy * m[4] + iz * m[8];
			oy = ix * m[1] + iy * m[5] + iz * m[9];
			oz = ix * m[2] + iy * m[6] + iz * m[10];
		}

		if (engineAxes)
		{
			FromEngineAxes(ox, oy, oz);
		}
	}

	if (mirrorX)
	{
		ox = -ox;
	}

	x = ox + tx; y = oy + ty; z = oz + tz;
}

//Normals take the rotation and not the translation, renormalised in case of scale
static void PlaceNormal(const float* m, PlacementReading reading, bool mirrorX, float& x, float& y, float& z)
{
	if (reading == Placement_TranslationOnly)
	{
		if (mirrorX)
		{
			x = -x;
		}

		return;
	}

	float ox = x, oy = y, oz = z;

	const bool engineAxes = (reading == Placement_RowVectorEngineAxes)
		|| (reading == Placement_TransposedEngineAxes);

	const bool transposed = (reading == Placement_Transposed)
		|| (reading == Placement_TransposedEngineAxes);

	if (engineAxes)
	{
		ToEngineAxes(ox, oy, oz);
	}

	const float ix = ox, iy = oy, iz = oz;

	//THE INVERSE-TRANSPOSE, NOT THE MATRIX. A normal has to stay perpendicular to its surface,
	//and under a NON-UNIFORM scale the matrix that moves the surface's points tips its normals
	//the wrong way - renormalising afterwards fixes the length and not the direction. Automation
	//does hand those over: a rear wing arrived scaled 0.9376 along X, where a face at 45 degrees
	//between X and Y came out 3.7 degrees off, enough to put a highlight in the wrong place.
	//BodyUnrotateNormal below already did this properly; this did not.
	//
	//Built from the cofactors, which ARE the inverse-transpose times the determinant. The
	//determinant's size drops out in the renormalise; only its SIGN is kept, so a matrix with a
	//reflection in it does not turn every normal inside out. For a pure rotation the cofactor
	//matrix equals the matrix itself, so every ordinary fixture comes out exactly as it did.
	//
	//The 3x3 is taken exactly as Place reads it, as rows, so a point p lands at p * A.
	float a[9];

	if (transposed)
	{
		a[0] = m[0]; a[1] = m[4]; a[2] = m[8];
		a[3] = m[1]; a[4] = m[5]; a[5] = m[9];
		a[6] = m[2]; a[7] = m[6]; a[8] = m[10];
	}
	else
	{
		a[0] = m[0]; a[1] = m[1]; a[2] = m[2];
		a[3] = m[4]; a[4] = m[5]; a[5] = m[6];
		a[6] = m[8]; a[7] = m[9]; a[8] = m[10];
	}

	const float c00 = a[4] * a[8] - a[5] * a[7];
	const float c01 = a[5] * a[6] - a[3] * a[8];
	const float c02 = a[3] * a[7] - a[4] * a[6];
	const float c10 = a[2] * a[7] - a[1] * a[8];
	const float c11 = a[0] * a[8] - a[2] * a[6];
	const float c12 = a[1] * a[6] - a[0] * a[7];
	const float c20 = a[1] * a[5] - a[2] * a[4];
	const float c21 = a[2] * a[3] - a[0] * a[5];
	const float c22 = a[0] * a[4] - a[1] * a[3];

	const float det = a[0] * c00 + a[1] * c01 + a[2] * c02;

	if (fabsf(det) > 1e-12f)
	{
		const float sign = det < 0.0f ? -1.0f : 1.0f;

		ox = (ix * c00 + iy * c10 + iz * c20) * sign;
		oy = (ix * c01 + iy * c11 + iz * c21) * sign;
		oz = (ix * c02 + iy * c12 + iz * c22) * sign;
	}
	else
	{
		//A collapsed matrix has no inverse; the old reading is the least-bad answer
		ox = ix * a[0] + iy * a[3] + iz * a[6];
		oy = ix * a[1] + iy * a[4] + iz * a[7];
		oz = ix * a[2] + iy * a[5] + iz * a[8];
	}

	if (engineAxes)
	{
		FromEngineAxes(ox, oy, oz);
	}

	if (mirrorX)
	{
		ox = -ox;
	}

	const float length = sqrtf(ox * ox + oy * oy + oz * oz);

	if (length > 1e-8f)
	{
		x = ox / length; y = oy / length; z = oz / length;
	}
}

//Turns a chunk the right way out, by measuring it rather than trusting anything.
//
//kn5 wants each triangle wound so that cross(b-a, c-a) points the same way as the stored
//vertex normals - verified against Kunos models, where a whole car body scores 37612
//triangles in agreement against 5 out. Automation's own winding already matches, so most
//chunks pass untouched.
//
//Mirrored parts are why this exists. A car is full of left/right pairs, and reflecting
//geometry reverses handedness, so a mirrored copy arrives wound the other way and renders
//inside-out. Automation flags them in data the mesh callback never sees, so instead of
//guessing, each chunk is asked which way round it actually is.
static void FixWinding(AuExpKn5::MeshPart& part)
{
	int agree = 0, disagree = 0;

	for (size_t i = 0; i + 2 < part.indices.size(); i += 3)
	{
		const AuExpKn5::Vertex& a = part.vertices[part.indices[i]];
		const AuExpKn5::Vertex& b = part.vertices[part.indices[i + 1]];
		const AuExpKn5::Vertex& c = part.vertices[part.indices[i + 2]];

		const float e1x = b.px - a.px, e1y = b.py - a.py, e1z = b.pz - a.pz;
		const float e2x = c.px - a.px, e2y = c.py - a.py, e2z = c.pz - a.pz;

		const float gx = e1y * e2z - e1z * e2y;
		const float gy = e1z * e2x - e1x * e2z;
		const float gz = e1x * e2y - e1y * e2x;

		const float nx = a.nx + b.nx + c.nx;
		const float ny = a.ny + b.ny + c.ny;
		const float nz = a.nz + b.nz + c.nz;

		const float gl = sqrtf(gx * gx + gy * gy + gz * gz);
		const float nl = sqrtf(nx * nx + ny * ny + nz * nz);

		if (gl < 1e-12f || nl < 1e-12f)
		{
			continue;
		}

		const float dot = (gx * nx + gy * ny + gz * nz) / (gl * nl);

		if (dot > 0.1f)       agree++;
		else if (dot < -0.1f) disagree++;
	}

	if (disagree > agree)
	{
		for (size_t i = 0; i + 2 < part.indices.size(); i += 3)
		{
			const unsigned short swap = part.indices[i + 1];

			part.indices[i + 1] = part.indices[i + 2];
			part.indices[i + 2] = swap;
		}
	}
}

//Puts the captured fixtures onto the car, choosing how to read their matrices by fitting
//the result to the body rather than by assuming a convention.
//
//A fixture belongs ON the shell - a badge, a vent, a light sits against the panel it is
//mounted to. So the reading that leaves every fixture closest to the bodywork is the one
//Automation meant. Guessing instead cost three rounds: applying the matrix to everything
//stood the car a third of a metre up, applying it to nothing piled all 142 fixtures at the
//middle of the car, and reading the rotation the wrong way round left them placed and
//scaled correctly but pointing in the wrong directions.
//A CAR CAN HAVE MORE EXHAUST TIPS THAN EXHAUST LINES.
//
//Measured on the Bweb 2000R Max Turbo, 2026-09-08, after the user reported one of its two pipes
//missing. `AddExhaust` was called ONCE - eight meshes, one path running from x -34.5 across to
//x +50.3 - while the car carries TWO mirrored EFT_EXHAUST fixtures, centred at x +/-0.5028.
//The line's tip mesh sits at x +50.28 cm, exactly the centre of the POSITIVE fixture. So the
//chrome tip exists once, around one fixture, and the other fixture is left as a bare dark
//parallax insert with no pipe around it - which is precisely what the car showed.
//
//This is not the "twin system gives two lines" case in the notes. Automation really does model
//this car with a single line, and the second tip is a FIXTURE that the line never reaches.
//
//flames.ini already assumes the second tip exists - it mirrors the single tip point and writes
//flames at +/-0.5028. This makes the geometry agree with that.
//
//ONLY THE TIP IS COPIED, not the system. Pipework under the floor is never seen and duplicating
//it would double its triangles for nothing; a part only counts as a tip if it sits inside a
//fixture's own footprint.
void AuExpManager::MirrorMissingExhaustTip()
{
	struct Span
	{
		static bool Centre(const AuExpKn5::MeshPart& part, float& x, float& z)
		{
			if (part.vertices.empty())
			{
				return false;
			}

			double sx = 0, sz = 0;

			for (size_t v = 0; v < part.vertices.size(); v++)
			{
				sx += part.vertices[v].px;
				sz += part.vertices[v].pz;
			}

			x = (float)(sx / (double)part.vertices.size());
			z = (float)(sz / (double)part.vertices.size());

			return true;
		}
	};

	//A fixture is 11 cm across on this car and a tip about 10, so a tip's centre lands within a
	//few centimetres of its fixture's. A sixth of a metre is comfortably inside the gap between
	//the two fixtures, which are a metre apart.
	//
	//NOT CALLED `NEAR`. That is a macro in the Windows headers, and it expands to nothing - the
	//declaration became `const float = 0.17f;` and the errors pointed thirty lines away. Same
	//trap as `small` from rpcndr.h, which cost a build in 2026-08.
	const float SAME_TIP = 0.17f;

	std::vector<float> fixtureX, fixtureZ;
	std::vector<size_t> tipParts;
	std::vector<float> tipX;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		const std::string& name = m_Model.parts[i].name;

		float cx = 0.0f, cz = 0.0f;

		if (!Span::Centre(m_Model.parts[i], cx, cz))
		{
			continue;
		}

		//The FIXTURE is "FX_EFixtureType__EFT_EXHAUST_n"; the LINE's meshes are "FX_EXHAUST_n".
		//Both contain "EXHAUST", so the fixture has to be excluded explicitly or every tip
		//matches itself.
		if (name.find("EFT_EXHAUST") != std::string::npos)
		{
			fixtureX.push_back(cx);
			fixtureZ.push_back(cz);
		}
		else if (name.compare(0, 11, "FX_EXHAUST_") == 0)
		{
			tipParts.push_back(i);
			tipX.push_back(cx);
		}
	}

	//NOT A RETURN, and this cost an export. The pipe-completion pass lives at the end of this
	//same function, so bailing out here skipped it entirely on a car with no EFT_EXHAUST
	//fixture - which is exactly the AVG MS5: twin pipes, no exhaust fixture. The pass looked
	//like it was failing its own test when it was simply never reached.
	//
	//The two passes answer different questions and neither needs the other: this one fills a
	//bare exhaust FIXTURE, the one below completes a PIPE beside a mirrored outlet.
	const bool haveBareFixtures = fixtureX.size() >= 2 && !tipParts.empty();

	for (size_t f = 0; haveBareFixtures && f < fixtureX.size(); f++)
	{
		bool covered = false;

		for (size_t t = 0; t < tipParts.size(); t++)
		{
			float tx = 0.0f, tz = 0.0f;
			Span::Centre(m_Model.parts[tipParts[t]], tx, tz);

			if (fabsf(tx - fixtureX[f]) < SAME_TIP && fabsf(tz - fixtureZ[f]) < SAME_TIP)
			{
				covered = true;
				break;
			}
		}

		if (covered)
		{
			continue;
		}

		m_ExhaustTipsBare++;

		//What SHOULD be here is whatever sits at the mirrored position. Copying from the mirror
		//rather than from "the nearest tip" keeps a car with an asymmetric system alone: if
		//nothing is opposite this fixture either, nothing is invented.
		std::vector<AuExpKn5::MeshPart> copies;

		for (size_t t = 0; t < tipParts.size(); t++)
		{
			float tx = 0.0f, tz = 0.0f;
			Span::Centre(m_Model.parts[tipParts[t]], tx, tz);

			if (fabsf(tx + fixtureX[f]) >= SAME_TIP || fabsf(tz - fixtureZ[f]) >= SAME_TIP)
			{
				continue;
			}

			AuExpKn5::MeshPart part = m_Model.parts[tipParts[t]];

			//Same trap as the rims and the suspension: reflecting flips handedness, so the
			//winding has to be reversed with it or the tip renders inside out.
			for (size_t v = 0; v < part.vertices.size(); v++)
			{
				part.vertices[v].px = -part.vertices[v].px;
				part.vertices[v].nx = -part.vertices[v].nx;
				part.vertices[v].tx = -part.vertices[v].tx;
			}

			for (size_t k = 0; k + 2 < part.indices.size(); k += 3)
			{
				const unsigned short swap = part.indices[k + 1];
				part.indices[k + 1] = part.indices[k + 2];
				part.indices[k + 2] = swap;
			}

			part.name += "_MIRROR";
			copies.push_back(part);
		}

		for (size_t c = 0; c < copies.size(); c++)
		{
			m_Model.parts.push_back(copies[c]);
			m_ExhaustTipsMirrored++;
		}
	}

	//THE PIPE THAT LEADS TO THE SECOND TIP.
	//
	//Automation models ONE exhaust line and can hand over TWO tips. Measured on the AVG MS5,
	//which has twin pipes:
	//
	//    mesh 23: 1014 verts  xform t  51.91, 36.33, -210.22     the right tip
	//    mesh 24: 1014 verts  xform t -51.91, 36.33, -210.22     the left tip, already given
	//    mesh 22:  168 verts  x 25.2..54.4                       the branch, RIGHT ONLY
	//
	//Both tips arrive; the pipework branches only one way, so the second tip floats with
	//nothing leading to it. That is the reported "only one of the actual exhaust pipes".
	//
	//MIRRORING IS NOT ASSUMED - IT IS READ OFF THE CAR. The user is right that some cars have
	//asymmetric exhausts, and on those nothing here should fire. The signal is Automation's
	//own: when it hands over a MIRRORED PAIR of parts at the outlet, it is declaring that this
	//car's outlet is symmetric, and only then is the unpaired pipe beside them completed. A
	//single tip has no pair, so a one-sided system is left exactly as it came.
	{
		std::vector<size_t> pipes;
		std::vector<float> px, py, pz;

		for (size_t i = 0; i < m_Model.parts.size(); i++)
		{
			if (m_Model.parts[i].name.compare(0, 11, "FX_EXHAUST_") != 0
				|| m_Model.parts[i].vertices.empty())
			{
				continue;
			}

			double ax = 0, ay = 0, az = 0;

			for (size_t v = 0; v < m_Model.parts[i].vertices.size(); v++)
			{
				ax += m_Model.parts[i].vertices[v].px;
				ay += m_Model.parts[i].vertices[v].py;
				az += m_Model.parts[i].vertices[v].pz;
			}

			const double n = (double)m_Model.parts[i].vertices.size();

			pipes.push_back(i);
			px.push_back((float)(ax / n));
			py.push_back((float)(ay / n));
			pz.push_back((float)(az / n));
		}

		//THE OUTLET END, wherever it is. Read as the aft-most exhaust geometry rather than
		//assumed to be the back of the car - a side-exit system ends beside the door.
		float outletZ = 0.0f;

		for (size_t i = 0; i < pipes.size(); i++)
		{
			if (i == 0 || pz[i] < outletZ)
			{
				outletZ = pz[i];
			}
		}

		//A third of a metre reaches from a tip back over the branch that feeds it, and stops
		//a long way short of the silencer - let alone the manifold, which on this car is two
		//and a half metres further forward and legitimately one-sided.
		const float OUTLET_REACH = 0.35f;

		//Off the centreline enough to have a side at all.
		const float OFF_CENTRE = 0.08f;

		//A pair is two parts the same size at mirrored positions. Loose on position because
		//they are separately transformed, tight on vertex count because that is exact.
		const float PAIR_TOLERANCE = 0.02f;

		bool outletIsMirrored = false;

		for (size_t i = 0; i < pipes.size() && !outletIsMirrored; i++)
		{
			if (pz[i] - outletZ > OUTLET_REACH || fabsf(px[i]) < OFF_CENTRE)
			{
				continue;
			}

			for (size_t j = 0; j < pipes.size(); j++)
			{
				if (j == i
					|| m_Model.parts[pipes[j]].vertices.size()
						!= m_Model.parts[pipes[i]].vertices.size())
				{
					continue;
				}

				if (fabsf(px[i] + px[j]) < PAIR_TOLERANCE
					&& fabsf(py[i] - py[j]) < PAIR_TOLERANCE
					&& fabsf(pz[i] - pz[j]) < PAIR_TOLERANCE)
				{
					outletIsMirrored = true;
					break;
				}
			}
		}

		if (outletIsMirrored)
		{
			std::vector<AuExpKn5::MeshPart> copies;

			for (size_t i = 0; i < pipes.size(); i++)
			{
				if (pz[i] - outletZ > OUTLET_REACH || fabsf(px[i]) < OFF_CENTRE)
				{
					continue;
				}

				bool paired = false;

				for (size_t j = 0; j < pipes.size() && !paired; j++)
				{
					if (j == i
						|| m_Model.parts[pipes[j]].vertices.size()
							!= m_Model.parts[pipes[i]].vertices.size())
					{
						continue;
					}

					paired = fabsf(px[i] + px[j]) < PAIR_TOLERANCE
						&& fabsf(py[i] - py[j]) < PAIR_TOLERANCE
						&& fabsf(pz[i] - pz[j]) < PAIR_TOLERANCE;
				}

				if (paired)
				{
					continue;
				}

				AuExpKn5::MeshPart part = m_Model.parts[pipes[i]];

				//Reflecting flips handedness, so the winding goes with it - the same trap as
				//the rims, the suspension and the exhaust tip.
				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					part.vertices[v].px = -part.vertices[v].px;
					part.vertices[v].nx = -part.vertices[v].nx;
					part.vertices[v].tx = -part.vertices[v].tx;
				}

				for (size_t k = 0; k + 2 < part.indices.size(); k += 3)
				{
					const unsigned short swap = part.indices[k + 1];
					part.indices[k + 1] = part.indices[k + 2];
					part.indices[k + 2] = swap;
				}

				part.name += "_MIRROR";
				copies.push_back(part);
			}

			for (size_t c = 0; c < copies.size(); c++)
			{
				m_Model.parts.push_back(copies[c]);
				m_ExhaustPipesMirrored++;
			}
		}
	}
}


void AuExpManager::PlaceFixtures()
{
	if (m_PendingFixtures.empty())
	{
		return;
	}

	//The body, thinned out - a few hundred points is plenty to measure closeness against
	std::vector<float> bodyX, bodyY, bodyZ;
	std::vector<float> bodyNX, bodyNY, bodyNZ;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		if (m_Model.parts[i].name.compare(0, 5, "BODY_") != 0)
		{
			continue;
		}

		const std::vector<AuExpKn5::Vertex>& verts = m_Model.parts[i].vertices;

		for (size_t v = 0; v < verts.size(); v += 7)
		{
			bodyX.push_back(verts[v].px);
			bodyY.push_back(verts[v].py);
			bodyZ.push_back(verts[v].pz);

			bodyNX.push_back(verts[v].nx);
			bodyNY.push_back(verts[v].ny);
			bodyNZ.push_back(verts[v].nz);
		}
	}

	//Row-vector, and not chosen by fitting - derived from the matrices themselves.
	//
	//Every matrix carries its translation in elements 12..14 (the number plate's reads
	//"0 36.1004 198.239 1"), and that IS the row-vector convention: the 3x3 rows are the
	//images of the basis vectors and v * M is the correct application. Automation is a UE4
	//game and this is UE4's FMatrix layout.
	//
	//The rear wing confirms it against something visible. Its matrix is
	//    0.937571  0            0
	//    0        -0.000706792 -1
	//    0         1           -0.000706792
	//which sends a point to (0.938x, z, -y) read as row-vector and to (0.938x, -z, y) read
	//transposed. Those differ by 180 degrees about the lateral axis - upside down AND
	//backwards, which is exactly how the wing came out while the transposed reading was in
	//use. A headlight cannot tell the two apart, because its matrix is nearly symmetric,
	//which is how a fit-based chooser talked itself into the wrong answer.
	//
	//An earlier version scored each reading by how close it left fixtures to the bodywork.
	//That metric cannot see an upside-down part - a flipped wing sits in the same place -
	//so it is gone rather than left in to pick wrongly again.
	const PlacementReading best = Placement_RowVector;

	m_PlacementChoice = "row-vector, from the matrix layout";

	//Apply the winner for real, and measure where each kind of fixture ended up
	for (size_t f = 0; f < m_PendingFixtures.size(); f++)
	{
		const PendingFixture& fixture = m_PendingFixtures[f];

		//No mirroring is applied here, because it is already in the matrix. A mirrored
		//fixture arrives with a REFLECTION baked into its 3x3 - the headlight's determinant
		//is -0.435, the grill's is negative, the interior's is -1 - so reflecting again on
		//top of that was undoing Automation's own work on 30 of 140 fixtures.
		//
		//What a reflection does need is the winding flipping, and FixWinding below measures
		//that per chunk rather than trusting the determinant.
		const bool mirrorX = false;

		FixtureBounds& box = m_FixtureBounds[fixture.label];

		//This one fixture on its own, for the aero grouping
		//An exhaust is measured the same way and for the same reason, so it rides along
		const bool exhaustPipe = fixture.label.find("EFT_EXHAUST") != std::string::npos;

		const bool aeroDevice = exhaustPipe
			|| fixture.label.find("EFT_WING") != std::string::npos
			|| fixture.label.find("EFT_LIP") != std::string::npos;

		AeroDevice device;
		device.label = fixture.label;

		bool deviceAny = false;

		//WHICH WAY THE PIPE POINTS, so the flame can follow it rather than always firing
		//backwards. Row 2 of the matrix, which is the fixture's own NORMAL.
		//
		//Every kind on the car agrees: headlight +Z at the nose, taillight -Z at the tail,
		//grill and number plate +Z, spoiler and bumper bar -Z, wing and scoop and aerial +Y,
		//side trim and handle and fuel cap along X. Nothing is inferred from the shape.
		//
		//SHAPE WAS TRIED AND IT FAILS. Taking the fixture's longest direction assumes an
		//exhaust is a tube, which a flush side outlet is not: it is a wide flat vent let into
		//the flank, 200 mm long by 85 tall by 69 thick, whose longest direction runs ALONG the
		//car while its bore points out through the panel. That sent the flame down the car.
		float pipeAxis[3] = { 0.0f, 0.0f, 1.0f };

		if (exhaustPipe)
		{
			//The same pair the vertices go through, so the axis lands in the same frame
			PlaceNormal(fixture.matrix, best, mirrorX,
				pipeAxis[0], pipeAxis[1], pipeAxis[2]);

			BodyUnrotateNormal(pipeAxis[0], pipeAxis[1], pipeAxis[2]);
		}

		//THE FIXTURE'S OWN THREE AXES, IN BODY SPACE.
		//
		//A `~prop:` marker names its rotation axis in the FIXTURE's space - "turn about my Y" -
		//and once the vertices are placed that direction is gone. So each unit axis is put
		//through THE SAME PAIR THE VERTICES GO THROUGH, exactly as the exhaust's pipe axis is
		//a few lines above, and lands in the same frame they do.
		//
		//IT HAS TO HAPPEN HERE AND NOT AT CAPTURE. The first attempt read the basis straight
		//out of the matrix when the fixture was pushed, which is wrong three times over: the
		//matrix may be read TRANSPOSED, it may need Automation's engine-axis swap, and a
		//mirrored fixture has its X flipped afterwards. None of that is known until `best` and
		//`mirrorX` are worked out, which is right here. Reading the raw matrix gave axes that
		//pointed somewhere else entirely - reported as everything turning the wrong way.
		float fixtureAxes[3][3] =
		{
			{ 1.0f, 0.0f, 0.0f },
			{ 0.0f, 1.0f, 0.0f },
			{ 0.0f, 0.0f, 1.0f },
		};

		for (int a = 0; a < 3; a++)
		{
			PlaceNormal(fixture.matrix, best, mirrorX,
				fixtureAxes[a][0], fixtureAxes[a][1], fixtureAxes[a][2]);

			BodyUnrotateNormal(fixtureAxes[a][0], fixtureAxes[a][1], fixtureAxes[a][2]);
		}

		for (size_t part = fixture.firstPart; part < fixture.endPart; part++)
		{
			for (int a = 0; a < 3; a++)
			{
				for (int k = 0; k < 3; k++)
				{
					m_Model.parts[part].axis[a][k] = fixtureAxes[a][k];
				}
			}

			std::vector<AuExpKn5::Vertex>& verts = m_Model.parts[part].vertices;

			for (size_t v = 0; v < verts.size(); v++)
			{
				//Back to centimetres, because the matrix works in Automation's units
				float x = verts[v].px * 100.0f;
				float y = verts[v].py * 100.0f;
				float z = verts[v].pz * 100.0f;

				Place(fixture.matrix, best, mirrorX, x, y, z);

				//Back to the body's own frame: take off its translation, then undo the rest
				//of its placement. The second half used to be missing, which tilted every
				//fixture on the car relative to the shell it is bolted to.
				float lx = x - m_BodyOffsetX;
				float ly = y - m_BodyOffsetY;
				float lz = z - m_BodyOffsetZ;

				BodyUnrotate(lx, ly, lz);

				verts[v].px = lx * 0.01f;
				verts[v].py = ly * 0.01f;
				verts[v].pz = lz * 0.01f;

				PlaceNormal(fixture.matrix, best, mirrorX, verts[v].nx, verts[v].ny, verts[v].nz);

				BodyUnrotateNormal(verts[v].nx, verts[v].ny, verts[v].nz);

				if (aeroDevice)
				{
					if (!deviceAny)
					{
						device.minX = device.maxX = verts[v].px;
						device.minY = device.maxY = verts[v].py;
						device.minZ = device.maxZ = verts[v].pz;
						deviceAny = true;
					}
					else
					{
						if (verts[v].px < device.minX) device.minX = verts[v].px;
						if (verts[v].px > device.maxX) device.maxX = verts[v].px;
						if (verts[v].py < device.minY) device.minY = verts[v].py;
						if (verts[v].py > device.maxY) device.maxY = verts[v].py;
						if (verts[v].pz < device.minZ) device.minZ = verts[v].pz;
						if (verts[v].pz > device.maxZ) device.maxZ = verts[v].pz;
					}
				}

				if (!box.any)
				{
					box.minX = box.maxX = verts[v].px;
					box.minY = box.maxY = verts[v].py;
					box.minZ = box.maxZ = verts[v].pz;
					box.any = true;
				}
				else
				{
					if (verts[v].px < box.minX) box.minX = verts[v].px;
					if (verts[v].px > box.maxX) box.maxX = verts[v].px;
					if (verts[v].py < box.minY) box.minY = verts[v].py;
					if (verts[v].py > box.maxY) box.maxY = verts[v].py;
					if (verts[v].pz < box.minZ) box.minZ = verts[v].pz;
					if (verts[v].pz > box.maxZ) box.maxZ = verts[v].pz;
				}
			}

			//Placing can mirror a part, which reverses its winding
			FixWinding(m_Model.parts[part]);
		}

		box.meshes += (unsigned int)(fixture.endPart - fixture.firstPart);

		if (aeroDevice && deviceAny)
		{
			//The exhaust is not an aero device - it only borrowed the box
			if (exhaustPipe)
			{
				const float len = sqrtf(pipeAxis[0] * pipeAxis[0]
					+ pipeAxis[1] * pipeAxis[1] + pipeAxis[2] * pipeAxis[2]);

				if (len > 0.5f)
				{
					const float axis[3] =
					{
						pipeAxis[0] / len, pipeAxis[1] / len, pipeAxis[2] / len
					};

					const float centre[3] =
					{
						(device.minX + device.maxX) * 0.5f,
						(device.minY + device.maxY) * 0.5f,
						(device.minZ + device.maxZ) * 0.5f
					};

					//WHICH END IS THE OUTLET IS NOT IN THE MATRIX. Half the fixtures on a car
					//are mirrored copies of the other half, and reflecting geometry flips its
					//normal, so the right-hand ones arrive pointing INBOARD - on this car the
					//handle, the fuel cap, the indicator and the exhaust all do.
					//
					//So the car decides. Along whichever axis the normal mostly runs, the exit
					//is the way that leads away from the centreline. The body is centred on x=0
					//and the shift has put the wheelbase midpoint on z=0, so "away" is simply
					//the sign of the fixture's own coordinate there.
					int dom = 0;

					for (int a = 1; a < 3; a++)
					{
						const float m = axis[a] < 0.0f ? -axis[a] : axis[a];
						const float b = axis[dom] < 0.0f ? -axis[dom] : axis[dom];

						if (m > b)
						{
							dom = a;
						}
					}

					float s = 1.0f;

					if (dom == 1)
					{
						//A vertical bore is a stack, and a stack points up
						s = axis[1] < 0.0f ? -1.0f : 1.0f;
					}
					else if (centre[dom] > 0.05f || centre[dom] < -0.05f)
					{
						s = axis[dom] * centre[dom] < 0.0f ? -1.0f : 1.0f;
					}

					device.dirX = axis[0] * s;
					device.dirY = axis[1] * s;
					device.dirZ = axis[2] * s;
					device.dirKnown = true;
				}

				m_ExhaustTips.push_back(device);
			}
			else
			{
				m_AeroDevices.push_back(device);
			}
		}
	}

	//KEPT BEFORE THE LIST GOES, because the alignment runs much later and needs to know where
	//each mesh sits. This was the whole of "no positions in the list": the positions were in the
	//list, and the MESH side of the comparison had already been thrown away here, so the match
	//could never run and quietly fell back to counting.
	//
	//Raw matrix translation in centimetres, uncompared to anything - the fixture list is in the
	//same units and the same space, which is the point.
	for (size_t p = 0; p < m_PendingFixtures.size(); p++)
	{
		const int idx = m_PendingFixtures[p].meshIndex;

		if (idx < 0 || m_MeshPlaces.find(idx) != m_MeshPlaces.end())
		{
			continue;
		}

		MeshPlace place;
		place.x = m_PendingFixtures[p].matrix[12];
		place.y = m_PendingFixtures[p].matrix[13];
		place.z = m_PendingFixtures[p].matrix[14];
		place.reach = m_PendingFixtures[p].reach;

		m_MeshPlaces[idx] = place;
	}

	m_PendingFixtures.clear();
}

//Undoes the body's rotation and scale on a point that has already had its translation
//subtracted. The identity until a car turns up whose body is placed by more than a shift,
//so this costs nine multiplies and changes nothing on most cars.
void AuExpManager::BodyUnrotate(float& x, float& y, float& z) const
{
	if (!m_BodyRotated)
	{
		return;
	}

	//Row-vector convention throughout: v' = v * M
	const float ox = x * m_BodyInv[0] + y * m_BodyInv[3] + z * m_BodyInv[6];
	const float oy = x * m_BodyInv[1] + y * m_BodyInv[4] + z * m_BodyInv[7];
	const float oz = x * m_BodyInv[2] + y * m_BodyInv[5] + z * m_BodyInv[8];

	x = ox;
	y = oy;
	z = oz;
}

//The same trip for a normal, which follows the transpose rather than the inverse. Identical
//for a rotation, and right rather than nearly-right if a scale ever appears.
void AuExpManager::BodyUnrotateNormal(float& x, float& y, float& z) const
{
	if (!m_BodyRotated)
	{
		return;
	}

	const float ox = x * m_BodyNrm[0] + y * m_BodyNrm[3] + z * m_BodyNrm[6];
	const float oy = x * m_BodyNrm[1] + y * m_BodyNrm[4] + z * m_BodyNrm[7];
	const float oz = x * m_BodyNrm[2] + y * m_BodyNrm[5] + z * m_BodyNrm[8];

	const float len = sqrtf(ox * ox + oy * oy + oz * oz);

	if (len > 1e-12f)
	{
		x = ox / len;
		y = oy / len;
		z = oz / len;
	}
}

//Half the track of one axle, from the tyre matrix where that was captured.
//
//Automation's reported track is not measured between tyre centres - it came out narrower than
//the car on all six axles across three cars, by 22 to 78 mm - so anything sized off it comes
//out too narrow. The wheel plane from the tyre matrix is the real figure. This is the one place
//that rule lives; the physics track, the brakes, the collider and the floor pan all ask here.
float AuExpManager::HalfTrack(int axle) const
{
	const float plane = axle == 0 ? m_Geometry.wheelPlaneFront : m_Geometry.wheelPlaneRear;

	//THE 0.1 FLOOR IS THE THIRD PLACE A THREE-WHEELER FALLS THROUGH, and this is the one that
	//puts the WHEELS where you see them - HalfTrack places the WHEEL_xx dummies. The physics
	//track and the tyre width were both corrected first and the car still showed its rear
	//wheels 1.32 m apart, because this accessor quietly fell back to Automation's reported
	//track for the graphics.
	//
	//A guard repeated in several places has to be fixed in all of them or the fix is invisible
	//in exactly the way this one was.
	if (plane > 0.1f || m_SingleWheelAxle[axle])
	{
		return plane;
	}

	return (axle == 0 ? m_Geometry.trackFront : m_Geometry.trackRear) * 0.5f;
}






//IS THIS DIFFUSE A PICTURE RATHER THAN A TILEABLE PATTERN?
//
//It decides whether the uv pass may box-map the material. Box-mapping projects a repeating
//pattern at one isotropic scale, which is right for wood grain or brushed metal and destroys
//anything that was drawn to fit a particular surface.
//
//THE OPACITY MAP ALONE WAS NOT ENOUGH, and a user's car found the hole. Automation offers a
//"custom image" paint where the owner supplies their own artwork; on the car in question it
//arrived as `M_Custom_Image_Paint_WorldSpace`, a 1920x1080 drawing covering the whole body,
//with a diffuse and NO opacity map - so it read as a grain and was box-mapped into a smear.
//
//Note it passed the stretch gate too: the material's MEDIAN stretch is 1.5, comfortably under
//the threshold of 5, but the gate is on the ninth decile PER PART, so the tail of the body
//tripped it and only some parts were re-projected. That is why it came out patchy rather than
//uniformly wrong, and why a median-based check would have said it was fine.
//
//Three tests, any one of which means "leave the uvs alone":
//
//  - an OPACITY map. The original rule, and still the right one for stitching and decals.
//  - a NON-SQUARE diffuse. A box map has a single scale, so a texture that is not square
//    cannot be a tile under it. Measured across the exported fleet: every square diffuse is
//    a grain (409 at 256x256, 72 at 1024x1024) and every non-square one is a picture -
//    number plates, dials, extinguisher labels, sponsor decals - bar stitching strips, which
//    carry an opacity map and were already exempt by the first test.
//  - Automation's own CUSTOM IMAGE naming. Belt and braces, and it says what it means.
bool AuExpManager::DiffuseIsArtwork(const AuExpKn5::Material& material) const
{
	if (material.opacityTexture != nullptr)
	{
		return true;
	}

	if (material.name.find("Custom_Image") != std::string::npos)
	{
		return true;
	}

	const AuCarExpTexture* diffuse = material.diffuseTexture;

	if (diffuse != nullptr && diffuse->GetWidth() != diffuse->GetHeight())
	{
		return true;
	}

	return false;
}


//How stretched a material's UVs are, measured per TRIANGLE and reported as a median.
//
//One unit of u covers so many metres of surface; so does one unit of v. A square in the texture
//stays square only if those two agree. The ratio between them is what turns a grille's square
//holes into diagonal bars.
//
//Per triangle rather than per mesh on purpose: meshes are merged by material, so a per-mesh uv
//span pools several panels and reads as anisotropic even when every panel is fine.
//
//Both sets are measured because Automation supplies two and this exporter only ever writes uv0
//for anything but a stamp. If a pattern looks deformed, the first question is whether the OTHER
//set is the one it was authored against.
void AuExpManager::MeasureUVStretch(int material, float& aniso0, float& aniso1,
	float& perMetre0) const
{
	std::vector<float> ratios0, ratios1, dens0;

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		const AuExpKn5::MeshPart& part = m_Model.parts[p];

		if (part.material != material || part.indices.size() < 3)
		{
			continue;
		}

		//A few hundred triangles is plenty for a median
		const size_t tris = part.indices.size() / 3;
		const size_t step = tris > 400 ? tris / 400 : 1;

		for (size_t t = 0; t < tris; t += step)
		{
			const AuExpKn5::Vertex& a = part.vertices[part.indices[t * 3 + 0]];
			const AuExpKn5::Vertex& b = part.vertices[part.indices[t * 3 + 1]];
			const AuExpKn5::Vertex& c = part.vertices[part.indices[t * 3 + 2]];

			const float e1[3] = { b.px - a.px, b.py - a.py, b.pz - a.pz };
			const float e2[3] = { c.px - a.px, c.py - a.py, c.pz - a.pz };

			for (int set = 0; set < 2; set++)
			{
				const float du1 = set ? (b.u1 - a.u1) : (b.u - a.u);
				const float dv1 = set ? (b.v1 - a.v1) : (b.v - a.v);
				const float du2 = set ? (c.u1 - a.u1) : (c.u - a.u);
				const float dv2 = set ? (c.v1 - a.v1) : (c.v - a.v);

				const float det = du1 * dv2 - du2 * dv1;

				if (det > -1e-12f && det < 1e-12f)
				{
					continue;
				}

				float tan[3], bit[3];

				for (int k = 0; k < 3; k++)
				{
					tan[k] = (dv2 * e1[k] - dv1 * e2[k]) / det;
					bit[k] = (du1 * e2[k] - du2 * e1[k]) / det;
				}

				const float lt = sqrtf(tan[0]*tan[0] + tan[1]*tan[1] + tan[2]*tan[2]);
				const float lb = sqrtf(bit[0]*bit[0] + bit[1]*bit[1] + bit[2]*bit[2]);

				if (lt < 1e-9f || lb < 1e-9f)
				{
					continue;
				}

				const float ratio = lt > lb ? lt / lb : lb / lt;

				if (set)
				{
					ratios1.push_back(ratio);
				}
				else
				{
					ratios0.push_back(ratio);
					dens0.push_back(1.0f / (lt > lb ? lt : lb));
				}
			}
		}
	}

	aniso0 = aniso1 = perMetre0 = 0.0f;

	if (!ratios0.empty())
	{
		std::sort(ratios0.begin(), ratios0.end());
		aniso0 = ratios0[ratios0.size() / 2];
	}

	if (!ratios1.empty())
	{
		std::sort(ratios1.begin(), ratios1.end());
		aniso1 = ratios1[ratios1.size() / 2];
	}

	if (!dens0.empty())
	{
		std::sort(dens0.begin(), dens0.end());
		perMetre0 = dens0[dens0.size() / 2];
	}
}


//How high the car's floor sits above the road, or zero if it was never established.
float AuExpManager::FloorHeight() const
{
	return (m_CarBounds.IsValid() && m_CarBounds.minY > 0.02f && m_CarBounds.minY < 0.5f)
		? m_CarBounds.minY
		: 0.0f;
}

//Replaces every @@GEO:KEY|fallback@@ with a measured figure, or with the fallback the Lua
//supplied when the measurement is missing. The fallback travels inside the token so the
//script keeps its own reasoning and stays readable on its own.
std::string AuExpManager::ResolveGeometryTokens(const std::string& text) const
{
	const float floor = FloorHeight();
	const float cg = m_Geometry.cgHeight;

	std::map<std::string, std::string> values;

	auto number = [](float v)
	{
		char buffer[32];
		sprintf_s(buffer, "%.4f", v);
		return std::string(buffer);
	};

	//Only when the user actually typed one; otherwise the Lua's fallback travels in the token
	if (m_SteerLock > 0.0f)
	{
		values["STEER_LOCK"] = number(m_SteerLock);
	}

	//WHERE AUTOMATION PUTS THE CAMERAS.
	//
	//AddCameraPositions hands over a driver camera and a bonnet camera, and until now they
	//were measured, reported and then ignored - car.ini guessed the eye from the body's
	//bounding box instead. The driver camera IS the eye point, so there is nothing to derive.
	//
	//driverEye* is already lifted onto the ground datum where the body is; the bonnet camera
	//is raw, so it gets the same lift here.
	if (m_Geometry.driverEyeKnown)
	{
		values["EYE_X"] = number(m_Geometry.driverEyeX);
		values["EYE_Y"] = number(m_Geometry.driverEyeY);
		values["EYE_Z"] = number(m_Geometry.driverEyeZ);

		//The virtual mirror hangs off the eye rather than off the body, so it stays with the
		//driver on a car where the two disagree
		values["MIRROR_Y"] = number(m_Geometry.driverEyeY + 0.12f);

		//THE DASH CAMERA IS THE EYE, MOVED FORWARD. Measured across the 123 library cars that
		//carry both dash_cam.ini and a DRIVEREYES: sideways and in height the two agree EXACTLY
		//at the median (0.000 on both), and the dash camera sits a median 0.152 m further
		//forward. dash_cam.ini used to take the bounding-box guess for its position instead,
		//which on the test car was 8 cm off sideways and 18 cm low against Automation's camera.
		values["DASH_CAM_Z"] = number(m_Geometry.driverEyeZ + 0.15f);
	}

	if (m_BonnetCam.y != 0.0f || m_BonnetCam.z != 0.0f)
	{
		//SCALE is a local in the functions that use it rather than a shared constant, so
		//the centimetres-to-metres factor is spelled out here as it is everywhere else
		const float toMetres = 0.01f;
		const float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

		values["BONNET_X"] = number(m_BonnetCam.x * toMetres);
		float tiltY = 0.0f, tiltZ = 0.0f;
		AlignmentPitchShift(m_BonnetCam, tiltY, tiltZ);
		values["BONNET_Y"] = number(m_BonnetCam.y * toMetres + lift + m_CameraDatumFix + tiltY);
		values["BONNET_Z"] = number(m_BonnetCam.z * toMetres + m_Geometry.bodyShiftZ + tiltZ);
		m_BonnetCamFromEye = false;
	}
	else if (m_Geometry.driverEyeZ != 0.0f || m_Geometry.driverEyeY != 0.0f)
	{
		//SOME BODIES CARRY NO BONNET CAMERA AT ALL, and a bus is one: Automation handed over
		//(0, 0, 0) for it, so all three tokens fell back and the car went out with the script's
		//own 0.90 m - which on a 12 m vehicle is the MIDDLE of the passenger cabin, below the
		//floor, looking at seats. Reported as a broken exterior camera, and it is.
		//
		//THE EYE IS THE ANCHOR, because it is the one camera Automation always places and the
		//fleet agrees with it closely. Measured over the 124 library cars that carry a driver
		//eye and both cameras, the bonnet camera sits a median 0.94 m AHEAD of the eye and 0.37
		//m BELOW it, and on the CENTRELINE - x is exactly 0 on three quarters of them, which is
		//why this does not try to follow the eye sideways.
		//
		//Held behind the nose, since a camera in front of the car draws nothing but sky on a
		//vehicle whose front is a flat wall.
		const float nose = m_CarBounds.IsValid()
			? m_CarBounds.maxZ + m_Geometry.bodyShiftZ - 0.05f : 0.0f;
		float ahead = m_Geometry.driverEyeZ + 0.94f;

		if (nose > 0.1f && ahead > nose)
		{
			ahead = nose;
		}

		values["BONNET_X"] = number(0.0f);
		values["BONNET_Y"] = number(m_Geometry.driverEyeY - 0.37f);
		values["BONNET_Z"] = number(ahead);
		m_BonnetCamFromEye = true;
	}

	//[DISCS_GRAPHICS] - VANILLA AC'S BRAKE GLOW.
	//
	//83 stock cars carry this section. It names one disc MESH per corner and AC heats them
	//from the brake temperature it is already simulating, so the rotors glow without CSP.
	//Our discs also carry the ksBrakeDisc shader, which is how CSP finds them - the two are
	//separate routes to the same effect and there is no harm in having both.
	//
	//The glow ceilings are the stock ones: fronts do most of the braking and run hotter, so
	//60 front against 24 rear is the shape every car that ships this section uses.
	{
		static const char* discKey[4] = { "DISC_LF", "DISC_RF", "DISC_LR", "DISC_RR" };

		std::string section;

		for (int c = 0; c < 4; c++)
		{
			if (m_DiscMeshName[c].empty())
			{
				continue;
			}

			section += discKey[c];
			section += "=";
			section += m_DiscMeshName[c];
			section += "\n";
		}

		if (!section.empty())
		{
			section = "[DISCS_GRAPHICS]\n" + section
				+ "FRONT_MAX_GLOW=60\nREAR_MAX_GLOW=24\n"
				+ "LAG_HOT=0.995\nLAG_COOL=0.98\n";
		}

		values["DISCS_GRAPHICS"] = section;
	}

	//THE PHYSICS TRACK, TAKEN FROM THE SAME HUBS THE GRAPHICS USE.
	//
	//These are the planes the wheel dummies are written at, so filling them in here is what
	//stops the contact patch sitting inboard of the tyre you can see. Where no hub was found
	//the planes stay zero and Automation's own figure travels in the token instead.
	//
	//Widening an axle reduces its lateral load transfer, so this is a HANDLING change as well
	//as a cosmetic one - on the test car the rear goes from 1.2700 to about 1.3279, which is
	//a little more rear grip than the car was being simulated with.
	//THE 0.1 FLOOR HAS TO LET A THREE-WHEELER THROUGH. A single central wheel measures about
	//0.036 here, so the plain guard would drop the very measurement that was just accepted
	//upstream and leave Automation's wide figure in the token instead.
	if (m_Geometry.wheelPlaneFront > 0.1f || m_SingleWheelAxle[0])
	{
		values["TRACK_FRONT"] = number(m_Geometry.wheelPlaneFront * 2.0f);
	}

	if (m_Geometry.wheelPlaneRear > 0.1f || m_SingleWheelAxle[1])
	{
		values["TRACK_REAR"] = number(m_Geometry.wheelPlaneRear * 2.0f);
	}

	//NO TYRE-WIDTH HALVING. Both installed three-wheelers write half-width on their single
	//axle - the Reliant 0.0675 against its own 0.135 pair - and that was copied here, on the
	//reasoning that two coincident wheels would otherwise have twice the contact patch.
	//
	//**The user says Automation already accounts for it**, so the width that arrives is
	//already the right one and halving it again would leave the axle with half the grip it
	//should have. Removed. The mods do it because THEY are working from a real car's spec
	//sheet, which we are not.

	//HOW FAR THE REAL WHEEL IS FROM WHERE AUTOMATION SAID IT WAS.
	//
	//TRACK above became the measured plane on 2026-08-27, but the SCRIPT still builds the
	//wishbones, the strut and the axle links around Automation's reported figure, because a
	//measurement made here cannot reach a script that has already run. The two disagree by
	//51 mm on a hot hatch and 425 mm on a lifted truck, and the linkage is laid out for the
	//narrower car - chassis pivots end up outboard of where they were designed, and anything
	//sized as a FRACTION of track ends up too small.
	//
	//So the difference travels as a token instead. The script tags each affected number with
	//how much of this delta it wants: a pivot fixed relative to the car's centreline takes all
	//of it, a point placed at a fraction of half track takes that fraction. See SUSPX_FRONT
	//in ResolvePlainTokens.
	//NOT FOR A THREE-WHEELER. Tried 2026-09-08 and REVERTED - it made the car undriveable,
	//with extreme toe on both rear wheels the moment it spawned.
	//
	//What it produced, against the Reliant which works:
	//
	//    ours      WBCAR_TOP_FRONT -0.1944   WBTYRE_TOP 0.1118   WBCAR_STEER -0.1794
	//    Reliant   WBCAR_TOP_FRONT -0.3035   WBTYRE_TOP 0.0340
	//
	//The shift itself behaved correctly: these coordinates are measured INBOARD FROM THE WHEEL
	//CENTRE, so a chassis pivot that stays put in space must move relative to a wheel that has
	//come 63.6 cm inboard, and an upright pivot that travels WITH the wheel must not. Each got
	//what it asked for.
	//
	//The geometry is still wrong, because the UPRIGHT was sized for a normal car. Its pivots
	//sit about 0.11 m inboard of the wheel centre, which on a wheel 0.026 m off the centreline
	//puts them 0.086 m past the middle of the car - and the tie rod's chassis end ends up on
	//the far side of its own upright end. The steering arm is then a few centimetres long and
	//pointing the wrong way, so the wheel swings to full lock on spawn.
	//
	//The Reliant does not shift anything: it BUILDS the upright pivots at the half-track, so
	//they land on the centreline, and leaves the chassis pivots at normal width. That is a
	//different construction, not a different offset, and it cannot be reached by patching
	//numbers after the script has run - see the note in the memory about why the Lua cannot
	//know it is a three-wheeler.
	//
	//So the linkage stays as the script built it. The wheels are in the right place and the
	//car drives; the suspension DRAWING is wrong, which is the lesser fault by a distance.
	if (m_Geometry.wheelPlaneFront > 0.1f && m_Geometry.trackFront > 0.1f)
	{
		values["SUSPX_SHIFT_FRONT"] =
			number(m_Geometry.wheelPlaneFront - m_Geometry.trackFront * 0.5f);
	}

	if (m_Geometry.wheelPlaneRear > 0.1f && m_Geometry.trackRear > 0.1f)
	{
		values["SUSPX_SHIFT_REAR"] =
			number(m_Geometry.wheelPlaneRear - m_Geometry.trackRear * 0.5f);
	}

	//THE TANK, as typed on the exporter page - see ExporterStringData_FuelTank.
	//
	//STARTING FUEL IS 46% OF IT, which is the fleet median: across 113 cars carrying both keys
	//FUEL sits at 0.33 to 0.56 of MAX_FUEL, median 0.46, and only 9 of them start full. The
	//old pair was a flat 30 of 50, a ratio of 0.60 and above the fleet's p75.
	//
	//IN AC'S LITRES, NOT THE FUEL'S. A litre of AC fuel is a fixed 0.75 kg whatever the car
	//burns, so the typed capacity is converted to the volume of AC fuel weighing the same - see
	//FuelProperties in the script, which measures the scale off Automation's own fuel data and
	//leaves it at 1 for petrol-ish fuels and electric cars.
	values["FUEL_MAX"] = number(m_FuelTankLitres * m_FuelVolumeScale);
	values["FUEL_START"] = number(m_FuelTankLitres * m_FuelVolumeScale * 0.46f);

	//WHERE THE NOSE IS, for the bumper camera. That camera used to sit at a hardcoded 1.90 m
	//forward on every car - a figure that happens to match the fleet median and is therefore
	//right for a normal saloon and wrong for a kart or a 5.6 m truck. The body's own front is
	//measured already; the camera goes just inside it so it is not floating in front of the
	//car.
	if (m_ModelMeasured && m_CarBounds.maxZ > 0.5f)
	{
		values["NOSE_Z"] = number(m_CarBounds.maxZ + m_Geometry.bodyShiftZ - 0.05f);
	}

	//THE TYRE RADII, so tyres.ini agrees with the wheels that were drawn. Corrected in
	//SavePlaceholderModel; these are only handed over.
	if (m_Geometry.wheelRadiusFront > 0.10f)
	{
		values["TYRE_RADIUS_FRONT"] = number(m_Geometry.wheelRadiusFront);
	}

	if (m_Geometry.wheelRadiusRear > 0.10f)
	{
		values["TYRE_RADIUS_REAR"] = number(m_Geometry.wheelRadiusRear);
	}

	//THE CENTRE OF MASS HEIGHT, published so BASEY can be worked out HERE from the tyre that
	//was actually measured rather than from the one the script was told about.
	if (m_Geometry.cgHeight > 0.05f)
	{
		values["CG_HEIGHT"] = number(m_Geometry.cgHeight);
	}

	//HOW MUCH PITCH THE TYRES ALONE WOULD GIVE THE PHYSICS, for BASEY to cancel - see the
	//note in ResolvePlainTokens. The body mesh already carries the whole attitude.
	if (m_Geometry.wheelRadiusRear > 0.10f && m_Geometry.wheelRadiusFront > 0.10f)
	{
		values["BASEY_TYRE_LEVEL"] =
			number(m_Geometry.wheelRadiusRear - m_Geometry.wheelRadiusFront);
	}

	//AND THE WHEELBASE - read, not re-derived.
	//
	//This used to measure the tyre matrices here on its own, which meant the physics file
	//and the graphics hubs each had their own idea of the wheelbase and only one of them
	//was corrected. SavePlaceholderModel now fixes m_Geometry.wheelbase before any reader
	//touches it, so this hands out that single value.
	if (m_Geometry.wheelbase > 0.5f)
	{
		values["WHEELBASE"] = number(m_Geometry.wheelbase);
	}

	if (m_ModelMeasured)
	{
		//The real outside box. The Lua asks for this first too, but its own source for the
		//car's dimensions returns nothing on this car, and its fallback - summing
		//Automation's mass vectors - is documented right there as landing at less than
		//half the true figure, because point masses carry no inertia of their own.
		char inertia[64];
		sprintf_s(inertia, "%.3f,%.3f,%.3f",
			m_ModelMaxX - m_ModelMinX,
			m_ModelMaxY - m_ModelMinY,
			m_ModelMaxZ - m_ModelMinZ);

		values["INERTIA"] = inertia;
	}

	if (floor > 0.0f && cg > 0.0f)
	{
		//A tank sits on the floor, not up in the cabin. Its centre goes a sensible tank's
		//half-depth above the floor; everything in car.ini is relative to the CG.
		values["TANK_Y"] = number((floor + 0.15f) - cg);

		//Where ride height is measured from - the floor, relative to the CG
		values["RIDE_PICKUP"] = number(floor - cg);

		//The lowest a setup may be wound down to, comfortably under the design floor
		values["MIN_HEIGHT"] = number(floor * 0.75f);
	}

	if (m_Geometry.axleRear < 0.0f)
	{
		//Ahead of the rear axle, which is where a tank goes on almost anything
		values["TANK_Z"] = number(m_Geometry.axleRear + 0.30f);
	}

	//Where the aero devices actually are, so aero.ini can stop guessing their heights.
	//
	//The Lua builds aero.ini from Automation's numbers and cannot see the car, so it had a
	//splitter hardcoded at 0.10 m and a rear wing at 0.95 m. A device's height is what sets
	//the pitching moment its downforce makes about the CG, so guessing it is not free.
	//
	//EVERY wing and lip is taken, however many there are, and split by which half of the car
	//it sits in - a canard and a dive plane on the nose add to the front, a wing and a
	//diffuser at the back add to the rear. Within a half they are combined by PLANFORM AREA,
	//so a full-width wing counts for more than a small spoiler and an endplate barely counts
	//at all. That is an approximation to how much force each makes, which is the right
	//weighting for a centre of pressure.
	//
	//Span is the group's full width, and chord is set so span x chord is the group's total
	//planform area - which keeps the pair meaningful when there are several devices.
	//
	//Heights come out relative to the CG, because that is what aero.ini measures from.
	if (cg > 0.0f && !m_AeroDevices.empty())
	{
		const float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

		const char* names[2] = { "FRONT_AERO", "REAR_AERO" };

		for (int half = 0; half < 2; half++)
		{
			double weight = 0.0, sumY = 0.0, sumZ = 0.0, area = 0.0;
			float minX = 1e9f, maxX = -1e9f;
			int count = 0;
			bool any = false;

			for (size_t d = 0; d < m_AeroDevices.size(); d++)
			{
				const AeroDevice& dev = m_AeroDevices[d];

				//FRONT OR REAR OF THE WHEELBASE MIDPOINT, which means adding bodyShiftZ - the
				//rule every other consumer of body space follows, and the geometry report's own
				//listing of these same boxes does. The devices are captured in the body's raw
				//space, where the midpoint is NOT at zero on an off-centre car: a Group C car
				//arrived with its body 10.35 cm forward. Without the shift, a device within that
				//distance behind the true middle - a full-length side skirt is the likely one -
				//was filed as FRONT, and gave both halves the wrong height and size.
				//
				//Checked against both Group C exports on 2026-09-16: nothing there sits in that
				//band. The DAW's side skirts are 3 mm forward of the true middle either way, so
				//no current car changes; this closes the case rather than fixing a car.
				const float centreZ = (dev.minZ + dev.maxZ) * 0.5f + m_Geometry.bodyShiftZ;
				const bool front = centreZ > 0.0f;

				if (front != (half == 0))
				{
					continue;
				}

				const float w = (dev.maxX - dev.minX) * (dev.maxZ - dev.minZ);

				if (w <= 0.0f)
				{
					continue;
				}

				weight += w;
				area += w;
				sumY += (double)w * ((dev.minY + dev.maxY) * 0.5f + lift);
				sumZ += (double)w * centreZ;

				if (dev.minX < minX) minX = dev.minX;
				if (dev.maxX > maxX) maxX = dev.maxX;

				count++;
				any = true;
			}

			if (!any || weight <= 0.0)
			{
				continue;
			}

			const float span = maxX - minX;

			std::string key(names[half]);

			values[key + "_Y"] = number((float)(sumY / weight) - cg);
			values[key + "_Z"] = number((float)(sumZ / weight));
			values[key + "_SPAN"] = number(span);
			values[key + "_CHORD"] = number(span > 0.01f ? (float)area / span : 1.0f);
			values[key + "_AREA"] = number((float)area);
			//The real number of devices in this half. It was always written as 0. No aero.ini
			//line reads it today - nor _Z - so it was a wrong value rather than a wrong car, but
			//a token that exists should not lie to whatever uses it next.
			values[key + "_COUNT"] = number((float)count);
		}
	}

	//@@GEODIV:KEY|value@@ writes value DIVIDED by the measured KEY.
	//
	//Needed because AC multiplies a wing's coefficient by its CHORD x SPAN. Everything here
	//is baked into CL_GAIN against an area of 1, so giving the wings their real dimensions
	//would multiply the downforce by the wing's area unless the gain is divided by it first.
	//The Lua computes the coefficient and only the DLL knows the area, so the division has
	//to happen on this side; the value travels inside the token.
	{
		size_t pos = 0;
		std::string built;
		built.reserve(text.size());

		std::string work = text;

		while (pos < work.size())
		{
			const size_t start = work.find("@@GEODIV:", pos);

			if (start == std::string::npos)
			{
				built.append(work, pos, std::string::npos);
				break;
			}

			built.append(work, pos, start - pos);

			const size_t end = work.find("@@", start + 9);

			if (end == std::string::npos)
			{
				built.append(work, start, std::string::npos);
				break;
			}

			const std::string body = work.substr(start + 9, end - start - 9);
			const size_t bar = body.find('|');

			const std::string key = bar == std::string::npos ? body : body.substr(0, bar);
			const std::string fallback = bar == std::string::npos ? "0" : body.substr(bar + 1);

			std::map<std::string, std::string>::const_iterator it = values.find(key);

			double result = atof(fallback.c_str());

			if (it != values.end())
			{
				const double divisor = atof(it->second.c_str());

				//A zero or silly area would blow the coefficient up, so it is left alone
				if (divisor > 0.0001)
				{
					result /= divisor;
				}
			}

			char buffer[32];
			sprintf_s(buffer, "%.5f", result);
			built.append(buffer);

			pos = end + 2;
		}

		return ResolvePlainTokens(built, values);
	}
}


//The ordinary @@GEO:KEY|fallback@@ pass
std::string AuExpManager::ResolvePlainTokens(const std::string& text,
	const std::map<std::string, std::string>& values)
{
	std::string out;
	out.reserve(text.size());

	size_t pos = 0;

	while (pos < text.size())
	{
		const size_t start = text.find("@@GEO:", pos);

		if (start == std::string::npos)
		{
			out.append(text, pos, std::string::npos);
			break;
		}

		const size_t end = text.find("@@", start + 6);

		if (end == std::string::npos)
		{
			out.append(text, pos, std::string::npos);
			break;
		}

		out.append(text, pos, start - pos);

		const std::string body = text.substr(start + 6, end - start - 6);
		const size_t bar = body.find('|');

		const std::string key = (bar == std::string::npos) ? body : body.substr(0, bar);
		const std::string fallback = (bar == std::string::npos) ? std::string() : body.substr(bar + 1);

		const std::map<std::string, std::string>::const_iterator found = values.find(key);

		//BASEY IS ADJUSTED, NOT REPLACED, because only the Lua can work out the rest of it.
		//
		//The body mesh is rotated by the car's whole attitude, so the PHYSICS must settle
		//LEVEL or the sim shows the rake twice - measured at 5.32 degrees against an intended
		//2.67. AC pitches the car on its own whenever the two axles carry different sized
		//tyres, because it puts each hub its own RADIUS above the road, and that is the part
		//to cancel here: the correction is half the radius difference at each end.
		//
		//It cannot be a plain value because BASEY is the sag calculation's answer and lives in
		//the script. The fallback travelling inside the token IS that answer, so it is read
		//back out and corrected, which keeps one copy of the physics.
		//@@GEO:SUSPX_<axle>|<value>|<coefficient>@@ - the script's own number, plus that
		//many times the half-track delta measured above. The coefficient is what makes one
		//token serve every field: 1.0 for a chassis pivot placed a fixed distance from the
		//centreline, 0.222 for a strut top mount placed at a fraction of half track, and so
		//on, sign included so the far side of the car moves the other way.
		//
		//Where no wheel plane was found the delta is simply absent and the script's value is
		//written through untouched, which is the same car we shipped before this existed.
		if (key == "SUSPX_FRONT" || key == "SUSPX_REAR")
		{
			double placed = atof(fallback.c_str());

			double coefficient = 1.0;
			const size_t split = fallback.find('|');

			if (split != std::string::npos)
			{
				coefficient = atof(fallback.c_str() + split + 1);
			}

			const std::map<std::string, std::string>::const_iterator shift =
				values.find(key == "SUSPX_FRONT" ? "SUSPX_SHIFT_FRONT" : "SUSPX_SHIFT_REAR");

			if (shift != values.end())
			{
				placed += atof(shift->second.c_str()) * coefficient;
			}

			char buffer[32];
			sprintf_s(buffer, "%.4f", placed);
			out += buffer;

			pos = end + 2;
			continue;
		}

		//@@GEO:ARB_<axle>|<fallback>|<twist>|<beam>|<arm>|<inset>|<multiplier>|<step>@@ - the
		//anti-roll bar, re-sized against the track that was MEASURED rather than the one
		//Automation reports.
		//
		//Automation gives the twist rate of the BAR, in Nm/rad. Its contribution to the car's
		//roll stiffness needs the geometry it is installed with, K = 4 * C * b^2 / a^2, with
		//the links at b = track/2 - inset. The script can only use the track Automation
		//QUOTES, and the two disagree - by 51 mm on a hot hatch, 425 mm on a lifted truck, and
		//on the three-wheeler Automation claims 1.32 m for two coincident rear wheels that
		//measure 0.061 m apart. Because the bar goes as b SQUARED, that last one was handed a
		//15392 Nm rear bar across an axle with no width for it to act across.
		//
		//b GOING NEGATIVE IS THE SINGLE-WHEEL TEST, and it needs no separate flag: a coincident
		//pair puts the drop links inboard of the car's centreline, which is nonsense, so the
		//axle gets no bar and no beam either. A torsion beam cannot couple one wheel to itself.
		//
		//The multiplier and step exist so the setup slider's ends move with the value - a range
		//built from the script's number around a bar the DLL re-sized would open off-centre.
		if (key == "ARB_FRONT" || key == "ARB_REAR")
		{
			double fields[7] = { 0, 0, 0, 0, 0, 1, 0 };
			int count = 0;
			size_t at = 0;

			while (count < 7)
			{
				fields[count++] = atof(fallback.c_str() + at);

				const size_t next = fallback.find('|', at);

				if (next == std::string::npos) break;

				at = next + 1;
			}

			//The script's own answer travels in field 0 already multiplied and rounded, so a
			//car with no measured hub writes exactly what it wrote before this token existed.
			double result = fields[0];

			const std::map<std::string, std::string>::const_iterator track =
				values.find(key == "ARB_FRONT" ? "TRACK_FRONT" : "TRACK_REAR");

			if (count == 7 && track != values.end())
			{
				const double measured = atof(track->second.c_str());
				const double arm = fields[3];

				if (arm > 0.01)
				{
					const double b = measured * 0.5 - fields[4];
					double value = 0.0;

					if (b > 0.0)
					{
						value = 4.0 * fields[1] * b * b / (arm * arm) + fields[2];
					}

					result = value * fields[5];

					//Rounding, to the step the slider advertises: negative rounds down for a
					//minimum, positive rounds up for a maximum, zero leaves the figure alone.
					const double step = fields[6];

					if (step < -0.5)
					{
						const double s = -step;
						result = std::floor(result / s) * s;
					}
					else if (step > 0.5)
					{
						result = std::ceil(result / step) * step;
					}
				}
			}

			if (result < 0.0) result = 0.0;

			char buffer[32];
			sprintf_s(buffer, "%.0f", result);
			out += buffer;

			pos = end + 2;
			continue;
		}

		//@@GEO:TYRE_FIT_<axle>|<fallback>|<c0>|<c1>|<c2>|<floor>@@ - a figure that depends on
		//the TYRE RADIUS, evaluated here with the radius that was actually measured:
		//
		//    max(floor, c0 + c1 * r + c2 * r * r)
		//
		//The Lua only knows the radius Automation QUOTES, and on a car whose drawn tyre is not
		//the quoted one the two can be far apart - the parade float quotes about 0.305 m and
		//draws 0.555. Everything that scales with the radius then came out for the wrong tyre:
		//the wheel's inertia (tyre term ~ r squared) about 2.7x too small, and the torque needed
		//to lock a wheel (~ r) 1.8x too small. The script therefore sends the formula instead of
		//the answer, and the fallback is its answer at the quoted radius - so a car with no
		//measured tyre writes exactly what it wrote before.
		if (key == "TYRE_FIT_FRONT" || key == "TYRE_FIT_REAR")
		{
			double fields[5] = { 0, 0, 0, 0, 0 };
			int count = 0;
			size_t at = 0;

			while (count < 5)
			{
				fields[count++] = atof(fallback.c_str() + at);

				const size_t next = fallback.find('|', at);

				if (next == std::string::npos) break;

				at = next + 1;
			}

			double result = fields[0];

			const std::map<std::string, std::string>::const_iterator radius =
				values.find(key == "TYRE_FIT_FRONT" ? "TYRE_RADIUS_FRONT" : "TYRE_RADIUS_REAR");

			if (count == 5 && radius != values.end())
			{
				const double r = atof(radius->second.c_str());

				if (r > 0.10)
				{
					result = fields[1] + fields[2] * r + fields[3] * r * r;

					if (result < fields[4]) result = fields[4];
				}
			}

			char buffer[32];
			sprintf_s(buffer, result >= 100.0 ? "%.0f" : "%.4f", result);
			out += buffer;

			pos = end + 2;
			continue;
		}

		if (key == "BASEY_FRONT" || key == "BASEY_REAR")
		{
			double basey = atof(fallback.c_str());

			//RECOMPUTED FROM THE TYRE THAT WAS ACTUALLY DRAWN, not from the one Automation
			//quotes. BASEY is the wheel centre's height relative to the car's centre of mass,
			//`radius - hCG`, and the script works its fallback out from `OverallDiameter`.
			//
			//THOSE TWO CAN DISAGREE BY A LOT. On a parade float with very tall tyres Automation
			//quoted a 560-660 mm range - about 610 mm, a 0.305 m radius - while the tyre mesh it
			//handed over measured **1110 mm**, a 0.555 m radius. The physics then believed the
			//wheel centre sat a quarter of a metre lower than the drawn wheel did, so the car
			//settled that much too high and the wheels sank into the road.
			//
			//It only shows on a car whose quoted tyre and drawn tyre differ - tall suspension or
			//a high profile. On an ordinary car the two agree and this changes nothing, which is
			//why every normal export has been correct and this one was not.
			//
			//`tyres.ini` was already right: SavePlaceholderModel measures the real mesh and
			//corrects these radii. Only BASEY was still reading the script's figure.
			//Read out of `values` rather than off the manager: this resolver is static, and
			//the corrected radii are published into that map already.
			const std::map<std::string, std::string>::const_iterator radius =
				values.find(key == "BASEY_FRONT" ? "TYRE_RADIUS_FRONT" : "TYRE_RADIUS_REAR");
			const std::map<std::string, std::string>::const_iterator centre =
				values.find("CG_HEIGHT");

			bool ownRadius = false;

			if (radius != values.end() && centre != values.end())
			{
				const double measured = atof(radius->second.c_str());
				const double cg = atof(centre->second.c_str());

				if (measured > 0.10 && cg > 0.05)
				{
					basey = measured - cg;
					ownRadius = true;
				}
			}

			//THE TYRE LEVELLING IS ONLY FOR THE SCRIPT'S ONE-RADIUS FIGURE.
			//
			//AC holds the CG `radius - BASEY` above the road at each end. The script's fallback
			//uses one radius for both axles, so there the ends really do differ by the tyres and
			//need levelling. But `measured - cg` above is already per axle: `radius - BASEY` comes
			//out as exactly `cg` at both ends, level by construction. Levelling that AGAIN raised
			//the smaller-tyred end by the whole radius difference - the R271, 310 mm front and
			//325 mm rear, sat 15 mm nose-up on track while the showroom (no physics) looked right.
			const std::map<std::string, std::string>::const_iterator adjust =
				values.find("BASEY_TYRE_LEVEL");

			if (!ownRadius && adjust != values.end())
			{
				const double half = atof(adjust->second.c_str()) * 0.5;

				basey += (key == "BASEY_FRONT") ? -half : half;
			}

			char buffer[32];
			sprintf_s(buffer, "%.4f", basey);
			out += buffer;

			pos = end + 2;
			continue;
		}

		out += (found != values.end()) ? found->second : fallback;

		pos = end + 2;
	}

	return out;
}

//Writes everything that was held back waiting for the meshes
void AuExpManager::FlushPendingFiles()
{
	for (size_t i = 0; i < m_PendingFiles.size(); i++)
	{
		const std::string resolved = ResolveGeometryTokens(m_PendingFiles[i].second);

		WriteExportFile(m_PendingFiles[i].first.c_str(), resolved.c_str(), (int)resolved.size());
	}

	//A FILE THIS EXPORT DID NOT PRODUCE MUST NOT SURVIVE FROM ONE THAT DID.
	//
	//Exporting writes over the car in place; it does not empty the folder first. So any file
	//that is only written SOMETIMES lingers once the condition stops holding, and AC reads what
	//is on disk rather than what was written today. This was found on an electric car that kept
	//spitting flame after flames were suppressed - the flames.ini beside it was nineteen minutes
	//older than everything else and nobody had asked for it.
	//
	//These are the conditional ones.
	//
	//ASKED OF WHAT WAS ACTUALLY WRITTEN THIS EXPORT, not of what the script handed over. The
	//first version asked the pending list (only files carrying a token) and deleted ers.ini the
	//moment it was written; the second asked the script's list, which missed every file the DLL
	//writes itself - lights.ini, flames.ini, mirrors.ini, the dash - so those were never cleaned
	//at all. Every writer now records its file (NoteWritten), and the files below that were not
	//recorded this time are removed.
	//
	//In two lists, because each is only trustworthy when its half of the export ran: if the
	//script failed and returned nothing its files are left alone rather than half-deleted, and
	//if the model was never measured the DLL's visual files are left alone for the same reason.
	static const wchar_t* const fromScript[] =
	{
		L"data/drs.ini",
		L"data/ers.ini",
		L"data/kers_coast.lut",
		L"data/kers_torque.lut",
		L"data/kers_gas.lut",
		L"data/ctrl_ers_0.ini",
		L"data/analog_instruments.ini",
		L"data/extra_animations.ini",
		L"data/wing_animations.ini",
		L"data/electronics.ini",
		L"data/abs.lut",
		L"data/traction_control.lut",
		L"data/tyres_thermal_std.lut",
		L"data/tyres_wear_std.lut",
		L"data/ai_tyres.ini",
		L"data/fuel_cons.ini",
		L"data/aero_active_body.lut",
		L"data/aero_active_front.lut",
		L"data/aero_active_rear.lut",
		L"data/aero_ctrl_gas.lut",
		L"data/aero_ctrl_brake.lut",
		L"data/aero_ctrl_latg.lut",
		L"data/final.rto",
		L"data/gear1.rto", L"data/gear2.rto", L"data/gear3.rto", L"data/gear4.rto",
		L"data/gear5.rto", L"data/gear6.rto", L"data/gear7.rto", L"data/gear8.rto",
		L"data/gear9.rto", L"data/gear10.rto",
	};

	static const wchar_t* const fromDll[] =
	{
		L"data/lights.ini",
		L"data/flames.ini",
		L"data/flame_presets.ini",
		L"data/mirrors.ini",
		L"data/digital_instruments.ini",
		L"extension/dash.lua",
		L"data/colliders.ini",
		L"data/ambient_shadows.ini",
		L"driver_base_pos.knh",
	};

	if (!m_LuaFilesProduced.empty())
	{
		for (size_t i = 0; i < sizeof(fromScript) / sizeof(fromScript[0]); i++)
		{
			if (!WasWritten(fromScript[i]))
			{
				//Forward slashes: Win32 accepts them and there is no escape left to get wrong
				DeleteFileW((m_ExportDirectory + L"/" + fromScript[i]).c_str());
			}
		}

		//The wing's keyframes are written by the model writer, and only for a car whose
		//wing_animations.ini names them - so that file decides whether the animation stays
		if (!WasWritten(L"data/wing_animations.ini"))
		{
			DeleteFileW((m_ExportDirectory + L"/animations/ACTIVE_WING.ksanim").c_str());
		}
	}

	if (m_ModelMeasured)
	{
		for (size_t i = 0; i < sizeof(fromDll) / sizeof(fromDll[0]); i++)
		{
			if (!WasWritten(fromDll[i]))
			{
				DeleteFileW((m_ExportDirectory + L"/" + fromDll[i]).c_str());
			}
		}
	}

	m_PendingFiles.clear();
}


//The key m_FilesWritten is kept under: lower case, forward slashes, relative to the car folder.
static std::wstring WrittenKey(const std::wstring& relative)
{
	std::wstring key = relative;

	for (size_t i = 0; i < key.size(); i++)
	{
		key[i] = (key[i] == L'\\') ? L'/' : (wchar_t)towlower(key[i]);
	}

	return key;
}

void AuExpManager::NoteWritten(const std::wstring& relative)
{
	m_FilesWritten.insert(WrittenKey(relative));
}

bool AuExpManager::WasWritten(const std::wstring& relative) const
{
	return m_FilesWritten.find(WrittenKey(relative)) != m_FilesWritten.end();
}

//The underside collision box - the thin slab AC rides over kerbs and asphalt on, which is
//a different thing from the body shell in collider.kn5.
//
//This lives in the DLL rather than the Lua because of one number: how high the car's floor
//sits above the road. That only reaches the plugin through the preview camera's bounding
//box, which the Lua never sees. Written from the Lua it had to fall back on
//SuspensionDetails.RideHeight, and those two disagree by ten centimetres - the box ended up
//hanging inside the bodywork instead of under it.
//
//Kunos' own advice is a single box running from the front axle to the rear.
//lights.ini - which meshes glow, and in what colour.
//
//The meshes are found by MATERIAL NAME, which is the one identifier on an Automation car
//that can be trusted. A modder can use any fixture as a tail light, and often does, but
//whatever they use they picked a light material for it - FixtureGlass_Brakelight,
//FixtureGlass_Headlight and so on come out of Automation's own library. It is the same
//reasoning BeamNG's exporter uses: its light animations key off
//material_51_fixtureglass_brakelight_008, not off anything about the shape.
//
//Only [LIGHT_n] and [BRAKE_n] are written. Across 38 stock lights.ini files those two
//account for 474 of the sections; the EMISSIVE_TURNSIGNAL and REFRACTING_HEADLIGHT ones
//are CSP extensions, so indicators and reversing lights have nowhere to go in base AC and
//are deliberately left out rather than wired to something that would light them wrongly.
//Borrows a driver pose from a car the user already owns.
//
//AC places the driver from driver_base_pos.knh - a fully posed skeleton, every bone with a
//hand-authored transform reaching that car's wheel and pedals. It is not derivable from
//anything Automation gives us and not something a plugin can synthesise sensibly. STEER_HR
//is not it either: that node is written and the driver still does not move without this.
//
//So the file is copied out of the user's OWN Assetto Corsa installation at export time.
//Nothing is redistributed - the exporter ships no Kunos content, it points a car at a pose
//already sitting on the same machine. It is only a starting point, but the driver can be
//dragged into place in Content Manager's showroom from there, which beats the middle of
//the car by a long way.
//Every Assetto Corsa install Steam knows about.
//
//Steam's own path first, then every library folder in libraryfolders.vdf - AC is often not
//on the same drive as Steam. Shared by the driver pose and the sound bank, both of which
//copy a file out of the user's OWN install rather than shipping one.
void AuExpManager::FindAcRoots(std::vector<std::wstring>& roots)
{
	wchar_t steamPath[MAX_PATH] = L"";
	DWORD size = sizeof(steamPath);

	if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath",
		RRF_RT_REG_SZ, nullptr, steamPath, &size) != ERROR_SUCCESS)
	{
		return;
	}

	std::vector<std::wstring> libraries;
	libraries.push_back(steamPath);

	//libraryfolders.vdf is plain text; every "path" line in it names another library
	{
		std::wstring vdfPath = steamPath;
		vdfPath += L"\\steamapps\\libraryfolders.vdf";

		std::ifstream vdf(vdfPath.c_str());
		std::string line;

		while (std::getline(vdf, line))
		{
			const size_t key = line.find("\"path\"");

			if (key == std::string::npos)
			{
				continue;
			}

			const size_t open = line.find('"', key + 6);
			const size_t close = (open == std::string::npos)
				? std::string::npos : line.find('"', open + 1);

			if (close == std::string::npos)
			{
				continue;
			}

			const std::string raw = line.substr(open + 1, close - open - 1);

			//The vdf escapes its own separators, so a doubled one collapses to a single
			std::string path;

			for (size_t i = 0; i < raw.size(); i++)
			{
				if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\')
				{
					i++;
				}

				path += raw[i];
			}

			//UTF-8, not one byte per character - see FromUtf8
			libraries.push_back(FromUtf8(path));
		}
	}

	for (size_t i = 0; i < libraries.size(); i++)
	{
		const std::wstring ac = libraries[i] + L"\\steamapps\\common\\assettocorsa";

		if (GetFileAttributesW((ac + L"\\content\\cars").c_str()) != INVALID_FILE_ATTRIBUTES)
		{
			roots.push_back(ac);
		}
	}
}


//How high a donor car actually revs, read from its ui_car.json.
//
//THE BANK HAS TO COVER THE ENGINE'S RANGE. An FMOD engine event is authored across a rev
//range, and asked for an RPM above the top of it the sound stops working - it flatlines or
//drops out rather than stretching. So capacity alone cannot pick a donor: a one-litre engine
//screaming to 9,000 needs a bank that goes there, and the abarth's stops at 6,500.
//
//Kunos pack data.acd, so engine.ini is not readable - but ui_car.json is plain and every car
//has one, and its torque curve's last point is the limiter. Parsed by hand rather than with a
//JSON reader because AC ships RAW NEWLINES inside JSON strings in these files, which a strict
//parser rejects outright. Only the shape matters here: ["rpm","value"] pairs inside one outer
//array, so bracket depth 2 is a pair and its first quoted number is the RPM.
float AuExpManager::DonorMaxRpm(const std::wstring& uiCarJson)
{
	std::ifstream in(uiCarJson.c_str(), std::ios::binary);

	if (!in.is_open())
	{
		return 0.0f;
	}

	const std::string all((std::istreambuf_iterator<char>(in)),
		std::istreambuf_iterator<char>());

	size_t key = all.find("\"torqueCurve\"");

	if (key == std::string::npos)
	{
		key = all.find("\"powerCurve\"");
	}

	if (key == std::string::npos)
	{
		return 0.0f;
	}

	int depth = 0;
	float best = 0.0f;

	for (size_t i = key; i < all.size(); i++)
	{
		const char c = all[i];

		if (c == '[')
		{
			depth++;

			//Depth two is one ["rpm","value"] pair
			if (depth == 2)
			{
				const size_t open = all.find('"', i);
				const size_t close = (open == std::string::npos)
					? std::string::npos : all.find('"', open + 1);

				if (close != std::string::npos)
				{
					const float rpm = (float)atof(all.substr(open + 1, close - open - 1).c_str());

					if (rpm > best)
					{
						best = rpm;
					}
				}
			}
		}
		else if (c == ']')
		{
			depth--;

			if (depth <= 0)
			{
				break;
			}
		}
	}

	return best;
}


//A sound bank, borrowed from a car the user already owns.
//
//AC will not make a noise without an FMOD bank, and Content Manager calls a car that has none
//CRITICALLY BROKEN. A bank cannot be synthesised - it is built by FMOD Studio, an authoring
//tool - so the only thing an exporter can do is point the car at one that already exists.
//
//NOTHING KUNOS IS SHIPPED. The bank is copied out of the user's own installation at export
//time, exactly as the driver pose already is, and never travels with this exporter.
//
//What makes it work is that a bank carries no car name at all: the donor's file and our copy
//of it are byte-identical, and grepping either for a car name finds nothing. The association
//lives entirely in sfx/GUIDs.txt, which maps a GUID to a PATH. So renaming the file and
//re-pointing the same GUIDs is the whole job - which is what Content Manager's own repair
//does, and what 665 installed cars are already doing.
//
//The file is built from AC's global content/sfx/GUIDs.txt:
//
//  bank:/common, the 23 bus:/ lines and the 6 vca:/ lines are shared by every car and are
//  copied over untouched - verified identical to a working car's file.
//
//  the donor's bank GUID is re-pointed at this car's folder name, in both the original and
//  a lower-case spelling, which is what CM's repair writes and costs nothing.
//
//  each of the donor's 15 event GUIDs - engine_ext/int, gear_*, limiter, skid_*, horn,
//  wind and the rest - is re-pointed at event:/cars/<this car>/<same event>.
//One embedded blob, by id. The Lua resource is fetched the same way over in dllmain.
bool AuExpManager::LoadBinaryResource(int id, const void** data, unsigned int* size)
{
	*data = nullptr;
	*size = 0;

	HMODULE module = GetModuleHandle(PROJECT_FILENAME);
	HRSRC found = FindResource(module, MAKEINTRESOURCE(id), TEXT("BINARY"));

	if (!found)
	{
		return false;
	}

	const unsigned int bytes = SizeofResource(module, found);
	HGLOBAL loaded = LoadResource(module, found);

	if (!loaded || bytes == 0)
	{
		return false;
	}

	*data = LockResource(loaded);
	*size = bytes;
	return *data != nullptr;
}

//THE SOUND BANK WE MAKE OURSELVES, which is the one an exported car can be given away with.
//
//Assetto Corsa will not run a car with no bank at all - it crashes - so a car needs one
//whether or not there is anything to put in it. What it does NOT need is Kunos' audio, and
//until now every exported car carried 37 MB of it, copied out of the exporting machine's own
//install and renamed. That is fine to drive and impossible to distribute, and the car's own
//License.txt claims everything beside it came from Automation.
//
//None of it is necessary. CSP plays loose files for fifteen of the sixteen events a car uses
//- which is already how the engine works - so the bank only has to exist and load. This one
//is built from the FMOD project Kunos ship in <AC>/sdk/audio with every asset replaced by
//silence, and it is 1.4 MB of nothing. See tools/makebank.py; it is embedded here rather than
//built during export so that nobody needs FMOD Studio installed.
//
//THE SAME BANK SERVES EVERY CAR. Only the file name and the GUID map differ, because a bank
//carries no car name anywhere - the map is what ties an event name to a GUID inside it.
bool AuExpManager::WriteSilentSound()
{
	std::wstring carName = m_ExportDirectory;
	const size_t slash = carName.find_last_of(L"\\/");

	if (slash != std::wstring::npos)
	{
		carName = carName.substr(slash + 1);
	}

	if (carName.empty())
	{
		return false;
	}

	CreateDirectory((m_ExportDirectory + L"\\sfx").c_str(), nullptr);

	const void* bankData = nullptr;
	unsigned int bankSize = 0;

	if (!LoadBinaryResource(IDR_SILENT_BANK, &bankData, &bankSize) || bankSize == 0)
	{
		return false;
	}

	const std::wstring bankTarget = m_ExportDirectory + L"\\sfx\\" + carName + L".bank";
	std::ofstream bank(bankTarget.c_str(), std::ios::binary | std::ios::trunc);

	if (!bank.is_open())
	{
		return false;
	}

	bank.write((const char*)bankData, (std::streamsize)bankSize);
	bank.close();

	//THE MAP, and this one needs no Assetto Corsa install to build. The bus and VCA entries a
	//car needs are declared by the same project our bank came from, so they are already in
	//the exported list beside it - the donor path had to read the game's global GUIDs.txt to
	//find them.
	const void* guidData = nullptr;
	unsigned int guidSize = 0;

	if (!LoadBinaryResource(IDR_SILENT_GUIDS, &guidData, &guidSize))
	{
		return false;
	}

	std::string carUtf8;
	{
		const int need = WideCharToMultiByte(CP_UTF8, 0, carName.c_str(), -1,
			nullptr, 0, nullptr, nullptr);

		if (need > 1)
		{
			carUtf8.resize((size_t)need - 1);
			WideCharToMultiByte(CP_UTF8, 0, carName.c_str(), -1,
				&carUtf8[0], need, nullptr, nullptr);
		}
	}

	std::string carLower = carUtf8;

	for (size_t i = 0; i < carLower.size(); i++)
	{
		carLower[i] = (char)tolower((unsigned char)carLower[i]);
	}

	//The bank was built from Kunos' example car, so that is the name its events wear inside
	//the exported list. Every one of them is re-pointed at this car.
	const std::string sourceCar = "tatuusfa1";
	const std::string bankKey = "bank:/" + sourceCar;
	const std::string eventKey = "event:/cars/" + sourceCar + "/";

	std::istringstream source(std::string((const char*)guidData, guidSize));
	std::string out;
	std::string line;
	int events = 0;

	while (std::getline(source, line))
	{
		while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == '\n'))
		{
			line.resize(line.size() - 1);
		}

		const size_t space = line.find(' ');

		if (space == std::string::npos)
		{
			continue;
		}

		const std::string guid = line.substr(0, space);
		const std::string path = line.substr(space + 1);

		//Shared by every car and copied untouched - our bank routes through the game's own
		//mixer, so these must keep the GUIDs the game knows them by.
		if (path == "bank:/common"
			|| path.compare(0, 5, "bus:/") == 0
			|| path.compare(0, 5, "vca:/") == 0)
		{
			out += line + "\n";
			continue;
		}

		if (path == bankKey)
		{
			//Both spellings, as Content Manager's repair writes
			out += guid + " bank:/" + carUtf8 + "\n";
			out += guid + " bank:/" + carLower + "\n";
			continue;
		}

		if (path.compare(0, eventKey.size(), eventKey) == 0)
		{
			//Both spellings, like the bank - see the note in CopyDonorSound
			out += guid + " event:/cars/" + carUtf8 + "/"
				+ path.substr(eventKey.size()) + "\n";

			if (carLower != carUtf8)
			{
				out += guid + " event:/cars/" + carLower + "/"
					+ path.substr(eventKey.size()) + "\n";
			}

			events++;
		}
	}

	std::ofstream guids((m_ExportDirectory + L"\\sfx\\GUIDs.txt").c_str(),
		std::ios::binary | std::ios::trunc);

	if (!guids.is_open())
	{
		return false;
	}

	guids << out;
	guids.close();

	m_SoundDonor.clear();
	m_SoundSilent = true;
	m_SoundEvents = events;
	return true;
}

//A GUID out of the text AC writes in GUIDs.txt: {11d3c203-5e69-44fc-b59a-2de1bcf0c7b1}.
//
//The braces form parses straight into a GUID with CLSIDFromString, and a GUID's memory layout
//IS the byte layout a bank stores it in - first three fields little-endian, last eight as
//written - so the parsed struct can be compared against the file directly.
static bool ParseGuidText(const std::string& text, GUID* out)
{
	if (text.size() < 38 || text[0] != '{')
	{
		return false;
	}

	wchar_t wide[64] = { 0 };
	const int n = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), wide, 63);

	if (n <= 0)
	{
		return false;
	}

	wide[n] = L'\0';
	return CLSIDFromString(wide, out) == NOERROR;
}


static std::string GuidToText(const GUID& g)
{
	char buffer[64];
	sprintf_s(buffer, sizeof(buffer),
		"{%08lX-%04hX-%04hX-%02hhX%02hhX-%02hhX%02hhX%02hhX%02hhX%02hhX%02hhX}",
		g.Data1, g.Data2, g.Data3, g.Data4[0], g.Data4[1], g.Data4[2], g.Data4[3],
		g.Data4[4], g.Data4[5], g.Data4[6], g.Data4[7]);
	return std::string(buffer);
}


//Every occurrence of one 16-byte GUID swapped for another. Same length in, same length out,
//so nothing in the file moves.
static size_t ReplaceGuidBytes(std::vector<char>& data, const GUID& from, const GUID& to)
{
	if (data.size() < sizeof(GUID))
	{
		return 0;
	}

	size_t hits = 0;

	for (size_t i = 0; i + sizeof(GUID) <= data.size(); i++)
	{
		if (memcmp(&data[i], &from, sizeof(GUID)) == 0)
		{
			memcpy(&data[i], &to, sizeof(GUID));
			hits++;
			i += sizeof(GUID) - 1;
		}
	}

	return hits;
}


static std::string WideToUtf8(const std::wstring& text)
{
	std::string out;
	const int need = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);

	if (need > 1)
	{
		out.resize((size_t)need - 1);
		WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, &out[0], need, nullptr, nullptr);
	}

	return out;
}


static std::string ReadWholeFile(const std::wstring& path)
{
	std::ifstream in(path.c_str(), std::ios::binary);

	if (!in.is_open())
	{
		return std::string();
	}

	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}


//WHERE A DONOR'S SOUND IDS ARE LISTED, AND UNDER WHICH NAME.
//
//A bank is useless without its map - AC finds every event by GUID - and the map lives in one of
//two places. Kunos cars are listed in the game's global content/sfx/GUIDs.txt and carry none of
//their own. A MOD car carries its own sfx/GUIDs.txt and is in the global list not at all, often
//under ANOTHER car's name: a mod built on a borrowed bank keeps that car's event paths, so a
//folder called Fox_Camaro can list `event:/cars/gallardo_police/...`.
//
//Only the global list used to be read. Reported 2026-12-01: players got no engine sound unless
//acTweaker made one. On a machine without every Kunos DLC the shortlist finds nothing and the
//search falls through to "anything installed", which is as likely a mod as not - its bank was
//copied, the global list had none of its events, and the car shipped with a map of shared
//entries only. The bank never resolved, so no engine; tyres, wind and gears come from AC's
//shared bank and kept playing, which is why only the engine went missing.
//
//AND THE MAP MUST MATCH THE BANK. Listing an engine is not enough: checked against a real
//install of 976 cars, a dozen mods carry a map left over from whatever they were built from -
//`event:/cars/abarth500/...` beside a bank that holds none of those GUIDs. Their own engine
//plays some other way; a copy of that bank under that map would be silent. So the engine_ext
//GUID has to be found IN the bank. FMOD keeps its GUIDs in the metadata at the front of the
//file (all of them inside the first 19 KB on the banks measured), so the first 512 KB is read
//rather than tens of megabytes of audio - the fallback search asks this of every car.
//
//Returns false when no map lists an engine the bank actually holds, so such a car is never chosen.
static bool EngineGuidInBank(const std::string& text, size_t engineLine, const std::wstring& bankPath)
{
	const size_t lineStart = text.rfind('\n', engineLine);
	const size_t from = lineStart == std::string::npos ? 0 : lineStart + 1;
	const size_t space = text.find(' ', from);

	GUID engine;

	if (space == std::string::npos || !ParseGuidText(text.substr(from, space - from), &engine))
	{
		return false;
	}

	std::ifstream in(bankPath.c_str(), std::ios::binary);

	if (!in.is_open())
	{
		return false;
	}

	std::vector<char> head(512 * 1024);
	in.read(&head[0], (std::streamsize)head.size());
	head.resize((size_t)in.gcount());

	for (size_t i = 0; i + sizeof(GUID) <= head.size(); i++)
	{
		if (memcmp(&head[i], &engine, sizeof(GUID)) == 0)
		{
			return true;
		}
	}

	return false;
}


static bool DonorGuidSource(const std::wstring& root, const std::wstring& car,
	const std::string& globalText, std::string* text, std::string& eventPrefix, bool& own)
{
	const std::wstring bank = root + L"\\content\\cars\\" + car + L"\\sfx\\" + car + L".bank";
	const std::string ownText = ReadWholeFile(root + L"\\content\\cars\\" + car + L"\\sfx\\GUIDs.txt");

	//The car's own map, under whatever name its events carry - the one holding engine_ext
	if (!ownText.empty())
	{
		const std::string marker = " event:/cars/";
		size_t at = 0;

		while ((at = ownText.find(marker, at)) != std::string::npos)
		{
			const size_t nameStart = at + marker.size();
			const size_t slash = ownText.find('/', nameStart);
			const size_t lineEnd = ownText.find_first_of("\r\n", nameStart);

			if (slash != std::string::npos && (lineEnd == std::string::npos || slash < lineEnd)
				&& ownText.compare(slash + 1, 10, "engine_ext") == 0
				&& EngineGuidInBank(ownText, at, bank))
			{
				eventPrefix = "event:/cars/" + ownText.substr(nameStart, slash - nameStart) + "/";
				if (text) *text = ownText;
				own = true;
				return true;
			}

			at = nameStart;
		}
	}

	//Otherwise the game's list, under the car's own folder name
	const std::string prefix = "event:/cars/" + WideToUtf8(car) + "/";
	const size_t engineAt = globalText.find(" " + prefix + "engine_ext");

	if (engineAt != std::string::npos && EngineGuidInBank(globalText, engineAt, bank))
	{
		eventPrefix = prefix;
		if (text) *text = globalText;
		own = false;
		return true;
	}

	return false;
}


//Is the bank at this path the silent one this exporter ships?
//
//Byte-for-byte against the embedded resource. A size check alone would be nearly as good and
//is not the question being asked; the file is 1.5 MB, so reading it costs nothing next to
//the rest of an export.
bool AuExpManager::IsOurSilentBank(const std::wstring& path)
{
	const void* silentData = nullptr;
	unsigned int silentSize = 0;

	if (!LoadBinaryResource(IDR_SILENT_BANK, &silentData, &silentSize) || silentSize == 0)
	{
		return false;
	}

	FILE* file = nullptr;

	if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file)
	{
		return false;
	}

	fseek(file, 0, SEEK_END);
	const long onDisk = ftell(file);

	if (onDisk != (long)silentSize)
	{
		fclose(file);
		return false;
	}

	fseek(file, 0, SEEK_SET);

	std::vector<char> existing(silentSize);
	const size_t read = fread(existing.data(), 1, silentSize, file);
	fclose(file);

	return read == silentSize
		&& memcmp(existing.data(), silentData, silentSize) == 0;
}


//Did an exporter older than 0.2.2 write this bank, with GUIDs of its own invention? See the note
//where CopyDonorSound calls it. False whenever there is any doubt, so a bank is only ever
//replaced when its engine GUID provably exists nowhere but in this car.
bool AuExpManager::IsOldRenamedBank(const std::wstring& guidsPath, const std::wstring& carName,
	const std::vector<std::wstring>& roots)
{
	auto lower = [](std::string text)
	{
		for (size_t i = 0; i < text.size(); i++)
		{
			text[i] = (char)tolower((unsigned char)text[i]);
		}

		return text;
	};

	const std::string map = ReadWholeFile(guidsPath);
	const size_t engine = map.find("/engine_ext");

	if (map.empty() || engine == std::string::npos || roots.empty())
	{
		return false;
	}

	const size_t lineStart = map.rfind('\n', engine);
	const size_t from = lineStart == std::string::npos ? 0 : lineStart + 1;
	const size_t space = map.find(' ', from);

	if (space == std::string::npos || space - from < 32)
	{
		return false;
	}

	const std::string guid = lower(map.substr(from, space - from));

	for (size_t r = 0; r < roots.size(); r++)
	{
		if (lower(ReadWholeFile(roots[r] + L"\\content\\sfx\\GUIDs.txt")).find(guid) != std::string::npos)
		{
			return false;
		}

		WIN32_FIND_DATAW found;
		HANDLE search = FindFirstFileW((roots[r] + L"\\content\\cars\\*").c_str(), &found);

		if (search == INVALID_HANDLE_VALUE)
		{
			continue;
		}

		bool elsewhere = false;

		do
		{
			if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || found.cFileName[0] == L'.'
				|| _wcsicmp(found.cFileName, carName.c_str()) == 0)
			{
				continue;
			}

			const std::string other = ReadWholeFile(roots[r] + L"\\content\\cars\\"
				+ found.cFileName + L"\\sfx\\GUIDs.txt");

			if (!other.empty() && lower(other).find(guid) != std::string::npos)
			{
				elsewhere = true;
			}
		}
		while (!elsewhere && FindNextFileW(search, &found));

		FindClose(search);

		if (elsewhere)
		{
			return false;
		}
	}

	return true;
}


bool AuExpManager::CopyDonorSound()
{
	//The car's folder name IS the name AC looks the bank up under
	std::wstring carName = m_ExportDirectory;

	const size_t slash = carName.find_last_of(L"\\/");

	if (slash != std::wstring::npos)
	{
		carName = carName.substr(slash + 1);
	}

	if (carName.empty())
	{
		return false;
	}

	//Never tread on a bank that is already there. A car that has been repaired by hand, or
	//given a real bank, must survive a re-export.
	const std::wstring bankTarget = m_ExportDirectory + L"\\sfx\\" + carName + L".bank";

	//A BANK ALREADY HERE IS LEFT ALONE - unless one was named in the settings, in which case
	//being ignored is exactly the wrong answer. Re-exporting over a previous export is the
	//normal case, so without this the donor box would appear to do nothing at all.
	const bool bankExists =
		GetFileAttributesW(bankTarget.c_str()) != INVALID_FILE_ATTRIBUTES;

	//...BUT NOT OUR OWN SILENT BANK. That guard is for a bank the user put there or repaired
	//by hand, and the silent one is neither: the exporter wrote it, on a request that has
	//since been withdrawn. Keeping it made a single silent export PERMANENT - the folder
	//survives every later export, so the car went on shipping with no tyres, wind, gear
	//shifts or bodywork forever after, with one line in the report to say why.
	//
	//That is exactly what happened: a car exported once during a silent-bank test still had
	//no tyre sound days later, and the engine kept working throughout because that comes
	//from the CSP script rather than the bank - so the car sounded fine and was not.
	//
	//Compared against the embedded resource rather than by name or size alone, because
	//"is this the file we wrote" is the actual question.
	std::vector<std::wstring> roots;
	FindAcRoots(roots);

	//...AND NOT ONE AN OLDER EXPORTER GAVE FRESH GUIDS. Up to 0.2.1 every borrowed bank had its
	//GUIDs swapped for new ones, and on public CSP and plain AC such a bank loads and plays no
	//engine at all - see the note below where the bank is copied. Kept, a player who updated
	//and re-exported would have gone on shipping that silent bank forever.
	//
	//Recognised by its engine GUID being found NOWHERE else: not in the game's global map and
	//not in any other installed car. A bank copied with its donor's own GUIDs, or swapped in by
	//Content Manager, always shares that GUID with the car it came from; only the old exporter
	//ever made one up. The installed copy of this same car is skipped - it carries the same map.
	if (bankExists && m_SoundDonorAsked.empty() && !IsOurSilentBank(bankTarget))
	{
		if (!IsOldRenamedBank(m_ExportDirectory + L"\\sfx\\GUIDs.txt", carName, roots))
		{
			m_SoundKept = true;
			return true;
		}

		m_SoundReplacedOld = true;
	}

	if (roots.empty())
	{
		return false;
	}

	//WHICH DONOR.
	//
	//CYLINDER COUNT FIRST, THEN ASPIRATION, and capacity only when the count is unknown. It
	//used to be capacity alone, on a note claiming aspiration needed an SDK resource this
	//plugin has not got - which was simply wrong, PeakBoost was being read for the ui_car
	//tag the whole time. Capacity is a poor key on its own: a turbocharged one-litre four
	//and a naturally aspirated one-litre triple are the same number and nothing like the
	//same noise.
	//
	//Three candidates a band because not everyone owns every car, and each list is ordered
	//by how close it sounds rather than how fast it is.
	const float litres = m_EngineLitres;

	//Naturally aspirated, by cylinder count
	static const wchar_t* na3[] = { L"ks_toyota_ae86", L"ks_mazda_mx5_cup", L"abarth500" };
	static const wchar_t* na4[] = { L"ks_mazda_mx5_cup", L"ks_toyota_ae86", L"ks_toyota_gt86" };
	static const wchar_t* na5[] = { L"ks_audi_sport_quattro", L"ks_audi_r8_plus", L"bmw_m3_e30" };
	static const wchar_t* na6[] = { L"bmw_m3_e30", L"ks_porsche_911_carrera_rsr", L"ks_toyota_gt86" };
	static const wchar_t* na8[] = { L"ferrari_458", L"ks_audi_r8_plus", L"ks_mercedes_amg_gt3" };
	static const wchar_t* na10[] = { L"ks_audi_r8_plus", L"ferrari_458", L"ks_lamborghini_huracan_gt3" };
	static const wchar_t* na12[] = { L"ks_lamborghini_countach", L"ks_maserati_250f_12cyl", L"ks_audi_r8_plus" };

	//Forced induction, which is a different noise at any size
	//The ae86 is naturally aspirated and does not belong in a turbo list on tone - it is here
	//because it revs to 8500 and the other two stop at 6500 and 6000. Measured the whole
	//shortlist: without it a turbocharged four revving past 7000 passed the rev filter on
	//NOTHING and came out silent. Wrong-sounding beats silent.
	static const wchar_t* t4[] = { L"abarth500", L"ks_alfa_mito_qv", L"ks_toyota_ae86" };
	static const wchar_t* t6[] = { L"bmw_1m", L"ks_nissan_gtr", L"ks_porsche_935_78_moby_dick" };
	static const wchar_t* t8[] = { L"ks_porsche_918_spyder", L"ks_nissan_gtr", L"bmw_1m" };

	const wchar_t* const* candidates = nullptr;

	if (m_EngineCylinders > 0)
	{
		if (m_EngineTurbo)
		{
			candidates = m_EngineCylinders <= 4 ? t4
				: (m_EngineCylinders <= 6 ? t6 : t8);
		}
		else
		{
			candidates = m_EngineCylinders <= 3 ? na3
				: (m_EngineCylinders == 4 ? na4
				: (m_EngineCylinders == 5 ? na5
				: (m_EngineCylinders <= 6 ? na6
				: (m_EngineCylinders <= 8 ? na8
				: (m_EngineCylinders <= 10 ? na10 : na12)))));
		}

		wchar_t why[128];

		swprintf_s(why, L"%d cylinders, %s", m_EngineCylinders,
			m_EngineTurbo ? L"forced induction" : L"naturally aspirated");

		m_DonorReason = why;
	}
	else
	{
		//No cylinder count, so fall back to what the old code did - but still split on
		//aspiration, which costs nothing and is known
		if (m_EngineTurbo)
		{
			candidates = litres < 2.2f ? t4 : (litres < 3.6f ? t6 : t8);
		}
		else
		{
			candidates = litres < 1.4f ? na3
				: (litres < 2.4f ? na4
				: (litres < 3.6f ? na6
				: (litres < 5.0f ? na8 : na12)));
		}

		m_DonorReason = FormatW(L"%.2f litres, %s (no cylinder count: %s)", litres,
			m_EngineTurbo ? L"forced induction" : L"naturally aspirated",
			m_CylindersFrom.empty() ? L"not reported" : m_CylindersFrom.c_str());
	}

	//What the bank has to reach. Anything above the donor's top note has no sound authored
	//for it, so the RPM test is a HARD filter and capacity only picks the shortlist.
	const float needRpm = m_EngineRpmLimit;

	std::wstring acRoot, donor;
	float donorRpm = 0.0f;

	auto bankPath = [](const std::wstring& root, const std::wstring& car)
	{
		return root + L"\\content\\cars\\" + car + L"\\sfx\\" + car + L".bank";
	};

	auto uiPath = [](const std::wstring& root, const std::wstring& car)
	{
		return root + L"\\content\\cars\\" + car + L"\\ui\\ui_car.json";
	};

	//Each install's global map, read once - the fallback search asks about every car
	std::map<std::wstring, std::string> globals;

	auto globalOf = [&globals](const std::wstring& root) -> const std::string&
	{
		std::map<std::wstring, std::string>::iterator found = globals.find(root);

		if (found == globals.end())
		{
			found = globals.insert(std::make_pair(root,
				ReadWholeFile(root + L"\\content\\sfx\\GUIDs.txt"))).first;
		}

		return found->second;
	};

	//A bank is only worth taking if its engine can be found again - see DonorGuidSource
	auto resolvable = [&globalOf](const std::wstring& root, const std::wstring& car)
	{
		std::string prefix;
		bool own = false;
		return DonorGuidSource(root, car, globalOf(root), nullptr, prefix, own);
	};

	//WHAT THE USER ASKED FOR, FIRST. Every automatic choice below is a guess at which real
	//car sounds closest to a described engine, and somebody who knows their own library
	//beats that guess. The rev test still applies - a bank has no sound above its own top
	//note whoever chose it - and failing it falls through to the automatic pick rather than
	//leaving the car silent, because a wrong-sounding engine beats no engine.
	if (!m_SoundDonorAsked.empty())
	{
		for (size_t r = 0; r < roots.size() && donor.empty(); r++)
		{
			if (GetFileAttributesW(bankPath(roots[r], m_SoundDonorAsked).c_str())
				== INVALID_FILE_ATTRIBUTES)
			{
				continue;
			}

			if (!resolvable(roots[r], m_SoundDonorAsked))
			{
				m_DonorRefused = FormatW(L"asked for %s but its sound map lists no engine event",
					m_SoundDonorAsked.c_str());
				continue;
			}

			const float rpm = DonorMaxRpm(uiPath(roots[r], m_SoundDonorAsked));

			if (needRpm > 0.0f && rpm > 0.0f && rpm < needRpm)
			{
				//The name is whatever was TYPED into the export dialog - see Format.
				m_DonorRefused = FormatW(L"asked for %s but it only revs to %.0f, needed %.0f",
					m_SoundDonorAsked.c_str(), rpm, needRpm);
				continue;
			}

			acRoot = roots[r];
			donor = m_SoundDonorAsked;
			donorRpm = rpm;
			m_DonorReason = L"named in the exporter settings";
		}

		if (donor.empty() && m_DonorRefused.empty())
		{
			m_DonorRefused = L"asked for " + m_SoundDonorAsked + L" but no such car is installed";
		}

		//Only the donor actually asked for may replace a bank that is already here. Falling
		//through to the automatic pick would quietly overwrite whatever was chosen last time
		//on the strength of a typo.
		if (bankExists && donor.empty())
		{
			m_SoundKept = true;
			return true;
		}
	}

	for (int c = 0; c < 3 && donor.empty(); c++)
	{
		for (size_t r = 0; r < roots.size() && donor.empty(); r++)
		{
			if (GetFileAttributesW(bankPath(roots[r], candidates[c]).c_str())
				== INVALID_FILE_ATTRIBUTES || !resolvable(roots[r], candidates[c]))
			{
				continue;
			}

			const float rpm = DonorMaxRpm(uiPath(roots[r], candidates[c]));

			//An unreadable curve is not evidence that it revs high enough
			if (needRpm > 0.0f && rpm < needRpm)
			{
				continue;
			}

			acRoot = roots[r];
			donor = candidates[c];
			donorRpm = rpm;
		}
	}

	//LAST RESORT, for an engine that revs past everything sensible. Measured across the
	//shortlists, the highest ceiling available is the 250f at 11,000 - so a race engine
	//spinning to 10,000 would otherwise match nothing and ship with no bank at all, which
	//Content Manager calls critically broken and which may stop the car loading. A
	//twelve-cylinder behind a four is plainly wrong and the report says so, but a car that
	//sounds wrong can be driven and fixed with the donor box; one that will not load cannot.
	if (donor.empty())
	{
		static const wchar_t* highest[] = { L"ks_maserati_250f_12cyl", L"ks_porsche_935_78_moby_dick" };

		for (int c = 0; c < 2 && donor.empty(); c++)
		{
			for (size_t r = 0; r < roots.size() && donor.empty(); r++)
			{
				if (GetFileAttributesW(bankPath(roots[r], highest[c]).c_str())
					== INVALID_FILE_ATTRIBUTES || !resolvable(roots[r], highest[c]))
				{
					continue;
				}

				acRoot = roots[r];
				donor = highest[c];
				donorRpm = DonorMaxRpm(uiPath(roots[r], highest[c]));
				m_DonorReason = L"LAST RESORT - nothing on the shortlist revs high enough, "
					L"name a donor in the exporter settings";
			}
		}
	}

	//Nothing in the band revs high enough - so take the BEST FIT from everything installed:
	//the lowest-revving car that still covers this engine. Closest above, rather than simply
	//the highest, because a bank authored to 9,000 sounds wrong on an engine that stops at
	//4,000. If nothing covers it at all, the highest available is the least bad answer and
	//the report says so.
	if (donor.empty())
	{
		float bestOver = 0.0f, bestAny = 0.0f;
		std::wstring overCar, overRoot, anyCar, anyRoot;

		for (size_t r = 0; r < roots.size(); r++)
		{
			const std::wstring cars = roots[r] + L"\\content\\cars\\";

			WIN32_FIND_DATAW found;
			HANDLE search = FindFirstFileW((cars + L"*").c_str(), &found);

			if (search == INVALID_HANDLE_VALUE)
			{
				continue;
			}

			do
			{
				if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
					|| found.cFileName[0] == L'.')
				{
					continue;
				}

				if (GetFileAttributesW(bankPath(roots[r], found.cFileName).c_str())
					== INVALID_FILE_ATTRIBUTES || !resolvable(roots[r], found.cFileName))
				{
					continue;
				}

				//Not another car this exporter wrote: its bank is borrowed already, or silent
				if (GetFileAttributesW((cars + found.cFileName + L"\\geometry_report.txt").c_str())
					!= INVALID_FILE_ATTRIBUTES)
				{
					continue;
				}

				const float rpm = DonorMaxRpm(uiPath(roots[r], found.cFileName));

				//anyCar.empty() first, so a car is still chosen when every curve reads
				//zero - an unreadable ui_car.json must not mean a silent car
				if (anyCar.empty() || rpm > bestAny)
				{
					bestAny = rpm;
					anyCar = found.cFileName;
					anyRoot = roots[r];
				}

				if (rpm >= needRpm && (overCar.empty() || rpm < bestOver))
				{
					bestOver = rpm;
					overCar = found.cFileName;
					overRoot = roots[r];
				}
			}
			while (FindNextFileW(search, &found));

			FindClose(search);
		}

		if (!overCar.empty())
		{
			acRoot = overRoot;
			donor = overCar;
			donorRpm = bestOver;
		}
		else if (!anyCar.empty())
		{
			acRoot = anyRoot;
			donor = anyCar;
			donorRpm = bestAny;
			m_SoundRpmShort = true;
		}
	}

	m_DonorRpm = donorRpm;

	if (donor.empty())
	{
		return false;
	}

	const std::wstring donorBank = acRoot + L"\\content\\cars\\" + donor + L"\\sfx\\"
		+ donor + L".bank";

	if (!CopyFileW(donorBank.c_str(), bankTarget.c_str(), FALSE))
	{
		return false;
	}

	m_SoundDonor = donor;

	//THE COPY KEEPS THE DONOR'S GUIDS - THE BANK IS COPIED BYTE FOR BYTE.
	//
	//It used to be given fresh ones: every GUID swapped in place inside the bank and the map
	//written to match, so the copy and its donor would not answer to the same identifiers if
	//both came to one session. That bank loaded and played on the development machine - which
	//runs a CSP PREVIEW (0.3.0-preview736). On public CSP and plain AC it loads and then every
	//event lookup fails with FMOD_ERR_EVENT_NOTFOUND: FMOD evidently keeps the GUIDs somewhere
	//a byte swap does not reach, and the preview resolves events another way.
	//
	//Reported 2026-12-01 as "no engine sound for effectively everyone unless acTweaker made
	//one". Reproduced here by dropping to CSP 0.2.11: the patched Aerovulpis was silent, and the
	//same car with an untouched copy of the Ferrari 458's bank and its own GUIDs played. That is
	//also what Content Manager's sound swap writes, and what hundreds of installed mod cars do.
	//
	//The cost is the old one, accepted: a car and its donor in the same session share
	//identifiers. A silent engine on every player's car was far worse.
	//
	//The shared mixer is left alone as before - see the copy-through below.
	//Now the map. Without it the bank is present and silent - AC resolves events by GUID.
	//Read from wherever the donor's events are actually listed: the game's global map for a
	//Kunos car, the car's own sfx/GUIDs.txt for a mod - see DonorGuidSource. Every pick above
	//was checked against it, so this only fails if a file vanished mid-export.
	std::string source, eventKey;
	bool ownMap = false;

	if (!DonorGuidSource(acRoot, donor, globalOf(acRoot), &source, eventKey, ownMap))
	{
		return true;
	}

	m_SoundMapOwn = ownMap;

	//UTF-8, because a car name can carry anything the user typed
	const std::string carUtf8 = WideToUtf8(carName);
	std::string carLower = carUtf8;

	for (size_t i = 0; i < carLower.size(); i++)
	{
		carLower[i] = (char)tolower((unsigned char)carLower[i]);
	}

	const std::string bankKey = "bank:/" + WideToUtf8(donor);

	//The donor's own GUID, unchanged - see the note above about why they are no longer swapped
	auto rename = [](const std::string& guid) -> std::string
	{
		return guid;
	};

	auto eachLine = [](const std::string& text, const std::function<void(const std::string&, const std::string&, const std::string&)>& visit)
	{
		size_t at = 0;

		while (at < text.size())
		{
			size_t end = text.find('\n', at);

			if (end == std::string::npos)
			{
				end = text.size();
			}

			std::string line = text.substr(at, end - at);
			at = end + 1;

			while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == '\n'))
			{
				line.resize(line.size() - 1);
			}

			const size_t space = line.find(' ');

			if (space != std::string::npos)
			{
				visit(line, line.substr(0, space), line.substr(space + 1));
			}
		}
	};

	auto shared = [](const std::string& path)
	{
		return path == "bank:/common" || path.compare(0, 5, "bus:/") == 0
			|| path.compare(0, 5, "vca:/") == 0;
	};

	std::string out;

	//THE SHARED ENTRIES, from the game's own list whenever there is one - identical for every
	//car, verified against a working car's file, and a mod's own map may leave some out.
	const std::string& global = globalOf(acRoot);
	const bool sharedFromGlobal = !global.empty();

	if (sharedFromGlobal)
	{
		eachLine(global, [&](const std::string& line, const std::string&, const std::string& path)
		{
			if (shared(path))
			{
				out += line + "\n";
			}
		});
	}

	std::set<std::string> banksWritten;

	eachLine(source, [&](const std::string& line, const std::string& guid, const std::string& path)
	{
		if (shared(path))
		{
			if (!sharedFromGlobal)
			{
				out += line + "\n";
			}

			return;
		}

		//The donor's bank. In the global map it is the one line named after the donor; in a
		//mod's own map it is whatever bank it lists, under whatever name it was built with.
		const bool isBank = ownMap
			? (path.compare(0, 6, "bank:/") == 0)
			: (path == bankKey);

		if (isBank)
		{
			const std::string useGuid = rename(guid);

			//Re-pointed at this car - both spellings, as CM's repair writes
			if (banksWritten.insert(useGuid).second)
			{
				out += useGuid + " bank:/" + carUtf8 + "\n";
				out += useGuid + " bank:/" + carLower + "\n";
			}

			return;
		}

		//And each of its events - IN BOTH SPELLINGS, like the bank.
		//
		//AC lowercases a car's folder name before it asks for anything: the log loads
		//`content/cars/djadania foxworks aerovulpis/sfx/djadania foxworks aerovulpis.bank`.
		//The bank line was always written twice for that reason, but the events only under the
		//folder's own capitals - so AC asked for event:/cars/djadania .../engine_ext, the map
		//only knew event:/cars/Djadania .../engine_ext, and FMOD answered
		//FMOD_ERR_EVENT_NOTFOUND. Every export has a capital somewhere in its name.
		//
		//Reported 2026-12-01 as "no engine sound for effectively everyone unless acTweaker made
		//one" - and reproduced here only after dropping from CSP 0.3.0-preview736 to the public
		//0.2.11. The preview matches regardless of case; public CSP and vanilla AC do not, which
		//is why the development machine never heard the problem.
		if (path.compare(0, eventKey.size(), eventKey) == 0)
		{
			const std::string useGuid = rename(guid);
			const std::string event = path.substr(eventKey.size());

			out += useGuid + " event:/cars/" + carUtf8 + "/" + event + "\n";

			if (carLower != carUtf8)
			{
				out += useGuid + " event:/cars/" + carLower + "/" + event + "\n";
			}

			m_SoundEvents++;
		}
	});

	std::ofstream guids((m_ExportDirectory + L"\\sfx\\GUIDs.txt").c_str(), std::ios::binary);

	if (guids.is_open())
	{
		guids.write(out.c_str(), (std::streamsize)out.size());
	}

	return true;
}


//WHICH POSE. It used to be the first car folder with a pose in it, in directory order - on
//the development machine a mod (2010_fit_rs_honda), and as easily another car this exporter
//had written, whose pose was itself borrowed and maybe dragged to fit a different body. Now,
//in order:
//
//  1. THIS CAR, already installed under the same folder name. Its pose is the one the user last
//     left it in - set with the acTweaker Driver app or by hand - so a re-export keeps it
//     instead of throwing it away every time.
//  2. A BASE-GAME KUNOS ROAD CAR, present in every install, so every user starts from the same
//     pose rather than from whatever happens to sort first on their machine.
//  3. The first other car with a pose, skipping cars this exporter wrote.
//
//Still copied out of the user's own install at export time - nothing ships with the exporter.
//3D AND INTERIOR FIXTURES NEVER TAKE THE BODY'S STAMP.
//
//The stamp is one car-wide cut-out layer laid over the body: the hole a vent or a light sits in.
//Every surface wearing a stamped material reads it through its second uv set, and a surface that
//is not part of the bodywork has a second uv set landing somewhere arbitrary in that layer - very
//often in a hole. In Automation a 3D fixture is never cut by it (the user, 2026-12-01).
//
//MaterialIsInterior already kept the stamp off the interior, but per MATERIAL and only when EVERY
//surface wearing it was named INTERIOR. Reported 2026-12-01 on the Z-Performance, whose interior
//is built from 3D fixtures: its seats (CS_suede_Inst, a 58,000-vertex 3D mesh plus a small
//INTERIOR one) came out 75% cut away, its Alcantara moldings half, a carbon door insert mostly
//gone - a 3D fixture is not named INTERIOR, so the shared material failed the all-or-nothing test.
//
//So it is decided per SURFACE, here, while the EFT_ names still say what each one is (merging by
//material comes next and loses them). A stamped material worn only by 3D or interior fixtures
//loses the stamp; one worn by those AND by bodywork is split, the 3D and interior surfaces getting
//a copy without it - and being a different material, the merge keeps them apart.
static int FixtureMeshIndex(const std::string& name);

static bool NeverStamped(const std::string& name, const std::set<int>& freeMeshes,
	const std::set<std::string>& allFreeTypes)
{
	if (name.find("EFT_3D") != std::string::npos || name.find("INTERIOR") != std::string::npos)
	{
		return true;
	}

	//A TYPE WHOSE EVERY FIXTURE IS 3D needs no position matching at all: all its meshes are 3D.
	//The alignment resolves only some list positions (415 of 512 on the Z-Performance), and the
	//one it missed there was the car's only LIP - 3D, carbon, and cut a third away.
	for (std::set<std::string>::const_iterator t = allFreeTypes.begin(); t != allFreeTypes.end(); ++t)
	{
		const size_t at = name.find("EFT_" + *t + "_");

		if (at != std::string::npos)
		{
			const size_t next = at + 4 + t->size() + 1;

			if (next < name.size() && isdigit((unsigned char)name[next]))
			{
				return true;
			}
		}
	}

	//AND ANY FIXTURE PLACED FREELY IN 3D, whatever its category - a free-placed WING is a WING.
	//The Z-Performance's rear wing flap is carbon on such a wing and came out 0% solid.
	const int mesh = FixtureMeshIndex(name);

	return mesh >= 0 && freeMeshes.count(mesh) != 0;
}


void AuExpManager::SplitStampByFixtureType()
{
	m_StampOffBodyNote.clear();

	//The script's list positions, turned into mesh indices through the alignment - the same way
	//the AC_MIRROR fixtures are, twin included for a mirrored one.
	std::set<int> freeMeshes;

	for (std::set<int>::const_iterator it = m_FreePositions.begin(); it != m_FreePositions.end(); ++it)
	{
		const std::map<int, int>::const_iterator at = m_FixtureAlignment.find(*it);

		if (at == m_FixtureAlignment.end())
		{
			continue;
		}

		freeMeshes.insert(at->second);

		const size_t line = (size_t)(*it - 1);

		if (*it >= 1 && line < m_FixtureTypeList.size()
			&& m_FixtureTypeList[line].find(" M ") != std::string::npos)
		{
			const int twin = MirrorOfMesh(at->second);

			if (twin >= 0)
			{
				freeMeshes.insert(twin);
			}
		}
	}

	m_FreeFixtureMeshes = (int)freeMeshes.size();
	m_StampErased = 0;

	//Types every listed fixture of which is 3D. A list entry STARTS with its type - "LIP 0.000
	//210.888 9.905", its position being the line number (the report prints that number in front,
	//which is what made the first version of this read the wrong word).
	std::map<std::string, int> typeTotal, typeFree;

	for (size_t line = 0; line < m_FixtureTypeList.size(); line++)
	{
		std::istringstream words(m_FixtureTypeList[line]);
		std::string type;
		words >> type;

		if (type.empty())
		{
			continue;
		}

		typeTotal[type]++;

		if (m_FreePositions.count((int)line + 1))
		{
			typeFree[type]++;
		}
	}

	std::set<std::string> allFreeTypes;

	for (std::map<std::string, int>::const_iterator t = typeTotal.begin(); t != typeTotal.end(); ++t)
	{
		if (t->second > 0 && typeFree[t->first] == t->second)
		{
			allFreeTypes.insert(t->first);
		}
	}

	const size_t materialCount = m_Model.materials.size();

	for (size_t m = 0; m < materialCount; m++)
	{
		if (!m_Model.materials[m].stamped)
		{
			continue;
		}

		std::vector<size_t> off;
		size_t wearers = 0;

		for (size_t p = 0; p < m_Model.parts.size(); p++)
		{
			if (m_Model.parts[p].material != (int)m)
			{
				continue;
			}

			wearers++;

			if (NeverStamped(m_Model.parts[p].name, freeMeshes, allFreeTypes))
			{
				off.push_back(p);
				continue;
			}

			//AND A FIXTURE THE STAMP WOULD ALL BUT ERASE. Nobody builds a fixture that is
			//invisible in Automation, so a surface the body's stamp cuts nine-tenths away is a
			//surface whose second uv set is not in the body's stamp space - whatever any flag
			//says. Found on the Z-Performance's front splitter: a GRILL that field 22 calls
			//conforming, with uv1 stretched 4.25 to 1, came out 0% solid. The body shell itself
			//is never second-guessed: it is what the stamp is for.
			if (m_Model.parts[p].name.compare(0, 4, "BODY") != 0)
			{
				const float cut = AuExpKn5::StampCutFraction(m_Model.stampTexture,
					m_Model.materials[m].stampChannel, m_Model.parts[p]);

				if (cut >= 0.9f)
				{
					off.push_back(p);
					m_StampErased++;
				}
			}
		}

		if (off.empty())
		{
			continue;
		}

		const bool mixed = off.size() < wearers;

		if (!mixed)
		{
			m_Model.materials[m].stamped = false;
		}
		else
		{
			AuExpKn5::Material copy = m_Model.materials[m];
			copy.stamped = false;
			m_Model.materials.push_back(copy);

			const int copyIndex = (int)m_Model.materials.size() - 1;

			for (size_t k = 0; k < off.size(); k++)
			{
				m_Model.parts[off[k]].material = copyIndex;
			}
		}

		m_StampOffBodyNote += FormatW(L"    %S: %u of %u surface(s) are 3D or interior fixtures - %s\n",
			m_Model.materials[m].name.c_str(), (unsigned int)off.size(), (unsigned int)wearers,
			mixed ? L"split, those without the stamp" : L"stamp dropped");
	}
}


bool AuExpManager::CopyDriverPose()
{
	static const wchar_t* const STOCK[] = { L"ks_mazda_mx5_nd", L"abarth500", L"bmw_m3_e30" };
	const wchar_t* const POSE = L"\\driver_base_pos.knh";

	std::vector<std::wstring> roots;
	FindAcRoots(roots);

	const size_t slash = m_ExportDirectory.find_last_of(L"\\/");
	const std::wstring self = (slash == std::wstring::npos)
		? m_ExportDirectory : m_ExportDirectory.substr(slash + 1);

	auto exists = [](const std::wstring& path)
	{
		return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
	};

	//Ours: every export carries its report, and its ui_car.json names this exporter as author.
	//Either is enough - a car packaged for sharing may have had the report left out.
	auto ours = [&exists](const std::wstring& folder)
	{
		if (exists(folder + L"\\geometry_report.txt"))
		{
			return true;
		}

		std::ifstream ui((folder + L"\\ui\\ui_car.json").c_str(), std::ios::binary);
		std::string text((std::istreambuf_iterator<char>(ui)), std::istreambuf_iterator<char>());

		return text.find("\"author\": \"Automation Assetto Corsa exporter") != std::string::npos;
	};

	std::wstring source, sourceName;
	int how = 0;

	for (size_t r = 0; r < roots.size() && how == 0 && !self.empty(); r++)
	{
		const std::wstring path = roots[r] + L"\\content\\cars\\" + self + POSE;

		if (exists(path))
		{
			source = path;
			sourceName = self;
			how = 1;
		}
	}

	for (size_t k = 0; k < sizeof(STOCK) / sizeof(STOCK[0]) && how == 0; k++)
	{
		for (size_t r = 0; r < roots.size() && how == 0; r++)
		{
			const std::wstring path = roots[r] + L"\\content\\cars\\" + STOCK[k] + POSE;

			if (exists(path))
			{
				source = path;
				sourceName = STOCK[k];
				how = 2;
			}
		}
	}

	for (size_t r = 0; r < roots.size() && how == 0; r++)
	{
		const std::wstring cars = roots[r] + L"\\content\\cars\\";

		WIN32_FIND_DATAW found;
		HANDLE search = FindFirstFileW((cars + L"*").c_str(), &found);

		if (search == INVALID_HANDLE_VALUE)
		{
			continue;
		}

		do
		{
			if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				|| found.cFileName[0] == L'.')
			{
				continue;
			}

			const std::wstring folder = cars + found.cFileName;

			if (exists(folder + POSE) && !ours(folder))
			{
				source = folder + POSE;
				sourceName = found.cFileName;
				how = 3;
			}
		}
		while (how == 0 && FindNextFileW(search, &found));

		FindClose(search);
	}

	if (how == 0)
	{
		return false;
	}

	const std::wstring target = m_ExportDirectory + POSE;

	//The export folder may BE the installed car, if someone points the exporter straight into
	//content\cars. Then the pose is already where it belongs and copying it onto itself fails.
	if (_wcsicmp(source.c_str(), target.c_str()) != 0
		&& !CopyFileW(source.c_str(), target.c_str(), FALSE))
	{
		return false;
	}

	NoteWritten(L"driver_base_pos.knh");
	m_DriverPoseSource = sourceName;
	m_DriverPoseHow = how;

	return true;
}


//extension/ext_config.ini - the CSP half of the lighting.
//
//lights.ini only makes a MESH GLOW. Nothing in base AC casts light onto the road, which is
//why the beams on the ground and the gizmos in Content Manager come from CSP rather than
//from anything we wrote, and why their count never matched our section count.
//
//Deliberately CSP only. Indicators and reversing lights have nowhere to live in base AC at
//all, and every section here is one CSP reads and stock AC ignores, so an install without
//it simply keeps the lights.ini behaviour and nothing breaks.
//
//The numbers are lifted from real CSP configs rather than invented: a headlight at colour
//intensity 20 over RANGE 210, a brake light at 3 over 4.
//Closes the underside of the car with a flat floor.
//
//Automation hands over the body as an open shell: there is no floor pan, because nothing in
//Automation ever looks underneath a car. Measured on the first car through here, 47% of the
//ground between the axles has NOTHING below 0.35 m over it - the lowest surface is the seats,
//the dashboard or the inside of the roof.
//
//In AC that is very visible. A low camera looks up into the cabin and sees interior trim lit
//as though it were bodywork, which reads as pale blotches under the car exactly where the
//shadow should be solid. It was mistaken for holes in the shadow for several rounds; a stock
//car in the same showroom has a smooth unbroken shadow, and a closed floor is the difference.
//
//The floor is built from the BODY meshes only. Fixtures are excluded deliberately: a rear
//wing's plan outline reaches past the bodywork, and following it would hang a slab of floor
//in mid air behind the car.
void AuExpManager::BuildFloorPan()
{
	//A body that already has a modelled underside does not want a second one laid over it,
	//so this is a checkbox rather than something the exporter decides for itself. The
	//coverage test below can tell what is missing, but not whether the author meant it.
	if (!m_ExportFloorPan || m_Model.parts.empty())
	{
		m_FloorPanQuads = 0;
		return;
	}

	//------------------------------------------------------------------ the body's own plan
	float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f, minY = 1e9f;
	bool anyBody = false;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		if (m_Model.parts[i].name.compare(0, 4, "BODY") != 0)
		{
			continue;
		}

		anyBody = true;

		const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[i].vertices;

		for (size_t k = 0; k < v.size(); k++)
		{
			if (v[k].px < minX) minX = v[k].px;
			if (v[k].px > maxX) maxX = v[k].px;
			if (v[k].pz < minZ) minZ = v[k].pz;
			if (v[k].pz > maxZ) maxZ = v[k].pz;
			if (v[k].py < minY) minY = v[k].py;
		}
	}

	if (!anyBody || !(maxX > minX && maxZ > minZ))
	{
		return;
	}

	//Roughly three centimetre cells. Fine enough that the edge disappears behind the sills,
	//coarse enough that the whole grid is a few thousand cells.
	const float CELL = 0.03f;

	const int nx = (int)((maxX - minX) / CELL) + 1;
	const int nz = (int)((maxZ - minZ) / CELL) + 1;

	if (nx < 4 || nz < 4 || nx > 400 || nz > 400)
	{
		return;
	}

	std::vector<unsigned char> covered((size_t)nx * nz, 0);
	std::vector<float> lowest((size_t)nx * nz, 1e9f);

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		if (m_Model.parts[i].name.compare(0, 4, "BODY") != 0)
		{
			continue;
		}

		const AuExpKn5::MeshPart& part = m_Model.parts[i];

		//Cell-centre sampling per triangle, same as the shadow silhouette
		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const AuExpKn5::Vertex& a = part.vertices[part.indices[t]];
			const AuExpKn5::Vertex& b = part.vertices[part.indices[t + 1]];
			const AuExpKn5::Vertex& c = part.vertices[part.indices[t + 2]];

			const float ax = (a.px - minX) / CELL, az = (a.pz - minZ) / CELL;
			const float bx = (b.px - minX) / CELL, bz = (b.pz - minZ) / CELL;
			const float cx = (c.px - minX) / CELL, cz = (c.pz - minZ) / CELL;

			const float area = (bx - ax) * (cz - az) - (cx - ax) * (bz - az);

			if (area > -1e-6f && area < 1e-6f)
			{
				continue;
			}

			const float inv = 1.0f / area;

			int x0 = (int)floorf(ax < bx ? (ax < cx ? ax : cx) : (bx < cx ? bx : cx));
			int x1 = (int)ceilf(ax > bx ? (ax > cx ? ax : cx) : (bx > cx ? bx : cx));
			int y0 = (int)floorf(az < bz ? (az < cz ? az : cz) : (bz < cz ? bz : cz));
			int y1 = (int)ceilf(az > bz ? (az > cz ? az : cz) : (bz > cz ? bz : cz));

			if (x0 < 0) x0 = 0;
			if (y0 < 0) y0 = 0;
			if (x1 > nx - 1) x1 = nx - 1;
			if (y1 > nz - 1) y1 = nz - 1;

			for (int y = y0; y <= y1; y++)
			{
				for (int x = x0; x <= x1; x++)
				{
					const float px = (float)x + 0.5f, py = (float)y + 0.5f;

					const float w0 = ((bx - px) * (cz - py) - (cx - px) * (bz - py)) * inv;
					const float w1 = ((cx - px) * (az - py) - (ax - px) * (cz - py)) * inv;
					const float w2 = 1.0f - w0 - w1;

					if (w0 < 0.0f || w1 < 0.0f || w2 < 0.0f)
					{
						continue;
					}

					const float yv = w0 * a.py + w1 * b.py + w2 * c.py;
					const size_t q = (size_t)y * nx + x;

					covered[q] = 1;

					if (yv < lowest[q])
					{
						lowest[q] = yv;
					}
				}
			}
		}
	}

	//------------------------------------------------------------------ how high to sit
	//
	//Level with the underbody the car already has - the sills and the valances - rather than
	//with its single lowest point, which is usually the front lip and would hang the floor
	//well below the sides. Median of what is genuinely low, so one stray vertex cannot move it.
	std::vector<float> lowCandidates;

	for (size_t q = 0; q < covered.size(); q++)
	{
		if (covered[q] && lowest[q] < minY + 0.25f)
		{
			lowCandidates.push_back(lowest[q]);
		}
	}

	if (lowCandidates.size() < 16)
	{
		return;
	}

	std::sort(lowCandidates.begin(), lowCandidates.end());
	const float floorY = lowCandidates[lowCandidates.size() / 2];

	//------------------------------------------------------------------ pull it in
	//
	//Two cells off every edge so the rim tucks up inside the bodywork instead of showing as a
	//lip, and clear of the wheels so the tyres do not cut through it.
	std::vector<unsigned char> keep = covered;

	for (int pass = 0; pass < 2; pass++)
	{
		std::vector<unsigned char> next = keep;

		for (int y = 0; y < nz; y++)
		{
			for (int x = 0; x < nx; x++)
			{
				if (!keep[(size_t)y * nx + x])
				{
					continue;
				}

				if (x == 0 || y == 0 || x == nx - 1 || y == nz - 1
					|| !keep[(size_t)y * nx + x - 1] || !keep[(size_t)y * nx + x + 1]
					|| !keep[(size_t)(y - 1) * nx + x] || !keep[(size_t)(y + 1) * nx + x])
				{
					next[(size_t)y * nx + x] = 0;
				}
			}
		}

		keep.swap(next);
	}

	//The MEASURED planes, not Automation's figure - the wheel wells have to start where the
	//wheels actually are, and its track is narrower than the car.
	const float trackF = HalfTrack(0) * 2.0f, trackR = HalfTrack(1) * 2.0f;
	const float widest = trackF > trackR ? trackF : trackR;
	const float tyreW = m_Geometry.tyreWidthFront > m_Geometry.tyreWidthRear
		? m_Geometry.tyreWidthFront : m_Geometry.tyreWidthRear;

	if (widest > 0.5f && tyreW > 0.05f)
	{
		const float inner = widest * 0.5f - tyreW * 0.5f - 0.04f;

		for (int y = 0; y < nz; y++)
		{
			for (int x = 0; x < nx; x++)
			{
				const float cx = minX + ((float)x + 0.5f) * CELL;

				if (cx < -inner || cx > inner)
				{
					keep[(size_t)y * nx + x] = 0;
				}
			}
		}
	}

	//------------------------------------------------------------------ emit
	//
	//One quad per run of cells along a row, so a floor that would otherwise be thousands of
	//tiny squares comes out as a few hundred strips.
	AuExpKn5::MeshPart floorPart;
	floorPart.name = "BODY_FLOOR";
	floorPart.material = (int)m_Model.materials.size();
	floorPart.transparent = false;

	AuExpKn5::Material floorMat;
	//The name is what the shade classifier reads, and "Matte" is what an underbody is
	floorMat.name = "AC_Underbody_Matte";
	floorMat.r = 20; floorMat.g = 20; floorMat.b = 20;
	floorMat.transparent = false;
	floorMat.alphaTest = false;

	int quads = 0;

	for (int y = 0; y < nz; y++)
	{
		int x = 0;

		while (x < nx)
		{
			if (!keep[(size_t)y * nx + x])
			{
				x++;
				continue;
			}

			int run = x;

			while (run < nx && keep[(size_t)y * nx + run])
			{
				run++;
			}

			const float x0 = minX + (float)x * CELL;
			const float x1 = minX + (float)run * CELL;
			const float z0 = minZ + (float)y * CELL;
			const float z1 = minZ + (float)(y + 1) * CELL;

			AuExpKn5::Vertex v[4];

			for (int k = 0; k < 4; k++)
			{
				v[k].py = floorY;
				v[k].nx = 0.0f; v[k].ny = -1.0f; v[k].nz = 0.0f;
				v[k].tx = 1.0f; v[k].ty = 0.0f; v[k].tz = 0.0f;
				v[k].u = 0.0f; v[k].v = 0.0f;
				v[k].u1 = 0.0f; v[k].v1 = 0.0f;
			}

			v[0].px = x0; v[0].pz = z0;
			v[1].px = x0; v[1].pz = z1;
			v[2].px = x1; v[2].pz = z1;
			v[3].px = x1; v[3].pz = z0;

			const unsigned short base = (unsigned short)floorPart.vertices.size();

			for (int k = 0; k < 4; k++)
			{
				floorPart.vertices.push_back(v[k]);
			}

			//Wound to face DOWN - this is only ever seen from underneath
			floorPart.indices.push_back(base);
			floorPart.indices.push_back((unsigned short)(base + 2));
			floorPart.indices.push_back((unsigned short)(base + 1));

			floorPart.indices.push_back(base);
			floorPart.indices.push_back((unsigned short)(base + 3));
			floorPart.indices.push_back((unsigned short)(base + 2));

			quads++;
			x = run;

			//kn5 indices are 16 bit, so a run of rows cannot share more than 65535 vertices
			if (floorPart.vertices.size() > 65000)
			{
				break;
			}
		}

		if (floorPart.vertices.size() > 65000)
		{
			break;
		}
	}

	if (quads == 0)
	{
		return;
	}

	m_Model.materials.push_back(floorMat);
	m_Model.parts.push_back(floorPart);

	m_FloorPanQuads = quads;
	m_FloorPanY = floorY;
}


//A separable box blur over one grey channel. Run twice it approximates a gaussian, which
//is all the shadow edges need.
static void BlurGrey(std::vector<unsigned char>& img, unsigned int width, unsigned int height,
	int radius)
{
	if (radius < 1 || img.size() < (size_t)width * height)
	{
		return;
	}

	std::vector<unsigned char> tmp(img.size());

	for (unsigned int y = 0; y < height; y++)
	{
		for (unsigned int x = 0; x < width; x++)
		{
			unsigned int sum = 0, n = 0;

			for (int k = -radius; k <= radius; k++)
			{
				const int sx = (int)x + k;

				if (sx >= 0 && sx < (int)width)
				{
					sum += img[(size_t)y * width + sx];
					n++;
				}
			}

			tmp[(size_t)y * width + x] = (unsigned char)(sum / (n ? n : 1));
		}
	}

	for (unsigned int y = 0; y < height; y++)
	{
		for (unsigned int x = 0; x < width; x++)
		{
			unsigned int sum = 0, n = 0;

			for (int k = -radius; k <= radius; k++)
			{
				const int sy = (int)y + k;

				if (sy >= 0 && sy < (int)height)
				{
					sum += tmp[(size_t)sy * width + x];
					n++;
				}
			}

			img[(size_t)y * width + x] = (unsigned char)(sum / (n ? n : 1));
		}
	}
}


//Automation's own engine audio, written out as WAV.
//
//AddEngineSamples is not in the SDK header - see the note at the entry point in dllmain.cpp
//for how it was found and how its signature was read off BeamNG's disassembly. That makes
//everything here a reading of an undocumented interface, so NOTHING is dereferenced until it
//has been probed behind a fault handler and the numbers have been checked for sense.
//
//Two things are unknown even given the signature, and both are settled by trying and
//checking rather than by assuming:
//
//  WHICH LAYOUT. An array of AuCarExpSoundSample, or an array of pointers to them. The class
//  has no virtuals, so its layout is buffer/count/rate/name and a stride of sizeof() - but a
//  pointer array would read a pointer where the buffer is and still look plausible at a
//  glance. Both are probed and the one whose rate and count come out sane is used; if both
//  do, the object layout wins, being what the class shape suggests.
//
//  WHETHER THE BUFFER OUTLIVES THE CALL. BeamNG's copy packs the pointer into a heap struct
//  and dispatches a task, which suggests it does, but nothing guarantees it. So the PCM is
//  copied and written HERE, in the callback, rather than kept for the end of the export.
namespace
{
	//Deliberately POD - a function using __try may not hold anything needing unwinding
	struct AuExpSampleView
	{
		const wchar_t* name;
		const float* data;
		unsigned int count;
		unsigned int rate;
	};

	//44,100 Hz is what the class documents and what BeamNG's WAVs carry; the range is wide
	//enough that a real change in Automation still passes and a misread pointer does not
	bool AuExpSamplePlausible(const AuExpSampleView& v)
	{
		return v.data != nullptr
			&& v.rate >= 8000 && v.rate <= 192000
			&& v.count >= 1 && v.count <= 50000000;
	}

	//One entry, read behind a fault handler. Returns false rather than letting a bad guess
	//at the layout take Automation down with it.
	bool AuExpProbeSample(const void* base, unsigned int index, bool pointerArray,
		AuExpSampleView* out)
	{
		__try
		{
			const AuCarExpSoundSample* one;

			if (pointerArray)
			{
				one = ((const AuCarExpSoundSample* const*)base)[index];
			}
			else
			{
				one = ((const AuCarExpSoundSample*)base) + index;
			}

			if (one == nullptr)
			{
				return false;
			}

			out->name = one->GetName();
			out->data = one->GetSamples();
			out->count = one->GetSampleCount();
			out->rate = one->GetSampleRate();

			//Touch the first and last sample, so a buffer that is not really there faults
			//HERE, inside the handler, rather than later in the middle of a write
			volatile float first = out->data[0];
			volatile float last = out->data[out->count - 1];
			(void)first;
			(void)last;

			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	//Copies PCM out from under the same handler
	bool AuExpCopySamples(const float* src, unsigned int count, float* dst)
	{
		__try
		{
			memcpy(dst, src, (size_t)count * sizeof(float));
			return true;
		}
		__except (EXCEPTION_EXECUTE_HANDLER)
		{
			return false;
		}
	}

	//Mono 32 bit float, which is exactly what arrives - no conversion, so what lands on disk
	//is what Automation computed. Format tag 3 is IEEE float; BeamNG ships its own the same
	//way, so anything that plays those plays these.
	bool AuExpWriteWav(const std::wstring& path, const float* data, unsigned int count,
		unsigned int rate)
	{
		std::ofstream out(path.c_str(), std::ios::binary);

		if (!out.is_open())
		{
			return false;
		}

		const unsigned int dataBytes = count * 4;
		const unsigned int riffSize = 4 + (8 + 18) + (8 + 4) + (8 + dataBytes);

		auto u32 = [&out](unsigned int v) { out.write((const char*)&v, 4); };
		auto u16 = [&out](unsigned short v) { out.write((const char*)&v, 2); };

		out.write("RIFF", 4);
		u32(riffSize);
		out.write("WAVE", 4);

		out.write("fmt ", 4);
		u32(18);
		u16(3);
		u16(1);
		u32(rate);
		u32(rate * 4);
		u16(4);
		u16(32);
		u16(0);

		//An IEEE-float WAV is required to carry a fact chunk
		out.write("fact", 4);
		u32(4);
		u32(count);

		out.write("data", 4);
		u32(dataBytes);
		out.write((const char*)data, (std::streamsize)dataBytes);

		return out.good();
	}
}


void AuExpManager::CaptureEngineSamples(const void* samples, unsigned int count)
{
	m_SampleLayout = "called, rejected";

	//A count that is not a small number means the signature is wrong, and the right move is
	//to walk away rather than to iterate over whatever this is
	if (samples == nullptr || count == 0 || count > 4096)
	{
		return;
	}

	m_SamplesOffered = (int)count;

	//Work out the layout on the FIRST entry, then hold to it for the rest
	AuExpSampleView probe;
	bool pointerArray = false;
	bool ok = false;

	if (AuExpProbeSample(samples, 0, false, &probe) && AuExpSamplePlausible(probe))
	{
		ok = true;
		pointerArray = false;
	}
	else if (AuExpProbeSample(samples, 0, true, &probe) && AuExpSamplePlausible(probe))
	{
		ok = true;
		pointerArray = true;
	}

	if (!ok)
	{
		return;
	}

	m_SampleLayout = pointerArray ? "array of pointers" : "array of objects";
	m_SampleRate = probe.rate;

	const std::wstring dir = m_ExportDirectory + L"\\sfx-samples";
	CreateDirectory(dir.c_str(), nullptr);

	std::vector<float> pcm;

	for (unsigned int i = 0; i < count; i++)
	{
		AuExpSampleView v;

		if (!AuExpProbeSample(samples, i, pointerArray, &v) || !AuExpSamplePlausible(v))
		{
			continue;
		}

		pcm.resize(v.count);

		if (!AuExpCopySamples(v.data, v.count, pcm.data()))
		{
			continue;
		}

		//Automation names them itself - EXH_1052 and so on, the RPM step. Anything odd in a
		//name would end up in a path, so only the characters a file name can carry survive.
		std::wstring name;

		for (int c = 0; v.name != nullptr && v.name[c] != 0 && c < 63; c++)
		{
			const wchar_t ch = v.name[c];

			name += (iswalnum(ch) || ch == L'_' || ch == L'-') ? ch : L'_';
		}

		if (name.empty())
		{
			wchar_t fallback[32];
			swprintf_s(fallback, L"sample_%u", i);
			name = fallback;
		}

		if (AuExpWriteWav(dir + L"\\" + name + L".wav", pcm.data(), v.count, v.rate))
		{
			m_SamplesWritten++;
			m_SampleSeconds += (double)v.count / (double)v.rate;
		}
	}
}


//Fixtures merged into one mesh per material, because Content Manager's LOD generator
//cannot reduce a car made of hundreds of small ones.
//
//Its decimation scripts never let a small mesh pay the global rate: below a threshold of
//min_keep / target_perc - 20 / 0.0574, or 348 triangles, at LOD B - the per-mesh keep rate
//ramps back up toward 1.0, so a fifty triangle piece keeps forty-three of them. CM's own
//comment puts the resulting overshoot at "typically <1% of the total triangle count for a
//car LOD", which is true of the two hundred-odd meshes a Kunos car has and not of the 682
//this one had: 385 of them sat under LOD B's threshold and 479 under LOD C's.
//
//That is also why LOD C came out BIGGER than LOD B. The lower the target, the higher the
//threshold, so past a point lowering the target protects more meshes than it shrinks.
//
//Running CM's curve over the real mesh sizes predicts 64k triangles at LOD B and 70k at
//LOD C as things stood, against 29k and 20k once merged - the right way round, and close
//to the 35k/15k the rest of the field uses.
//
//Merging BY MATERIAL is what makes this safe. Every per-material decision the writer makes
//- the shader, whether the mesh alpha tests, the stamp UV crop, whether it casts a shadow -
//is by definition identical across a group, so a merged mesh is drawn exactly as its parts
//were. It cuts draw calls in AC by the same factor, which is worth having on its own.
//Is a material's diffuse a PERFORATION MASK rather than a picture?
//
//A grille's map is black where the holes are and white where the metal is, with nothing in
//between - the two on this car measure 66% near-black, 34% near-white and 0.0% midtones. A
//photograph, a decal or a grain never looks like that. Tested rather than assumed from the
//material's name, because names are the modder's choice and this is a property of the pixels.
bool AuExpManager::DiffuseIsPerforationMask(const AuCarExpTexture* texture) const
{
	if (!texture || !texture->GetPixelBuffer())
	{
		return false;
	}

	//Single channel only. A colour map that happens to be high contrast is still a picture.
	if (texture->GetFormat() != AuCarExpPixelFormat_GreyScale)
	{
		return false;
	}

	const unsigned char* px = (const unsigned char*)texture->GetPixelBuffer();

	const size_t count = (size_t)texture->GetWidth() * texture->GetHeight();

	if (count < 64)
	{
		return false;
	}

	//A few thousand samples settles it
	const size_t step = count > 4096 ? count / 4096 : 1;

	size_t seen = 0, extreme = 0;

	for (size_t i = 0; i < count; i += step)
	{
		const unsigned char v = px[i];

		if (v < 32 || v > 223)
		{
			extreme++;
		}

		seen++;
	}

	//Allow a little antialiasing at the hole edges and nothing more
	return seen > 0 && extreme * 100 >= seen * 95;
}


//How many holes one repeat of a pattern contains.
//
//Counted along a band of rows and columns and taken as the median, because a single line
//through a honeycomb can miss every hole - the first attempt at this counted the middle row of
//a hex pattern and got zero. Wrapping runs are counted once.
//
//This is what makes one target hole size work for any pattern: the hood's grid holds a single
//hole per repeat and the scoop's honeycomb holds seven, so tiling both at the same rate would
//make one of them seven times the size of the other.
int AuExpManager::HolesPerRepeat(const AuCarExpTexture* texture) const
{
	if (!texture || !texture->GetPixelBuffer()
		|| texture->GetFormat() != AuCarExpPixelFormat_GreyScale)
	{
		return 1;
	}

	const unsigned char* px = (const unsigned char*)texture->GetPixelBuffer();

	const unsigned int w = texture->GetWidth(), h = texture->GetHeight();

	if (w < 4 || h < 4)
	{
		return 1;
	}

	std::vector<int> counts;

	for (int pass = 0; pass < 2; pass++)
	{
		const unsigned int outer = pass ? w : h;
		const unsigned int inner = pass ? h : w;
		const unsigned int stepOuter = outer > 32 ? outer / 32 : 1;

		for (unsigned int o = 0; o < outer; o += stepOuter)
		{
			int runs = 0;
			//FALSE, so a hole that starts on the very first pixel is counted like any other. This
			//began as true, which never saw that first run's rising edge - and the seam test below
			//then subtracted one for a hole wrapping from the end back to the start, removing a hole
			//that had only ever been counted once. Every line whose first pixel was dark came out
			//one short. The tile repeat is holes x HOLE_PITCH, so a short count drew every hole too
			//small: a two-hole pattern read as one at half size, a seven-hole honeycomb as six at 86%.
			//Checked 2026-09-16 by lifting this function out of the old and new source and feeding
			//both tileable patterns of 1, 2, 4 and 7 holes at five seam positions: the old code was
			//wrong on 9 of the 20, all of them multi-hole with the seam inside a hole; this is right
			//on all 20. Single-hole grids were never affected - a line that counts zero is dropped.
			bool prevDark = false;
			bool firstDark = false, lastDark = false;

			for (unsigned int k = 0; k < inner; k++)
			{
				const unsigned int x = pass ? o : k;
				const unsigned int y = pass ? k : o;

				const bool dark = px[(size_t)y * w + x] < 128;

				if (k == 0) firstDark = dark;
				if (k + 1 == inner) lastDark = dark;

				if (dark && !prevDark)
				{
					runs++;
				}

				prevDark = dark;
			}

			//A hole split across the seam is one hole, not two
			if (firstDark && lastDark && runs > 0)
			{
				runs--;
			}

			if (runs > 0)
			{
				counts.push_back(runs);
			}
		}
	}

	if (counts.empty())
	{
		return 1;
	}

	std::sort(counts.begin(), counts.end());

	const int median = counts[counts.size() / 2];

	return median > 0 ? median : 1;
}


//SQUARE HOLES COME OUT SQUARE.
//
//A perforation pattern is the one thing on a car where the MAPPING has to be isotropic: a
//photograph can be stretched a little and still read, but a grid of square holes stretched
//29 to 1 becomes a field of thin diagonal bars, which is what the Group C car's hood grille
//came out as.
//
//Automation's uv0 on those panels is genuinely that anisotropic, and its uv1 is no better -
//worse on the front scoop by a factor of fifteen - so there is no set to switch to. It projects
//these patterns some other way, as Unreal materials commonly do.
//
//What makes this cheap is that the distortion is UNIFORM within a mesh: the hood measures a
//median stretch of 29.26 against a 90th percentile of 30.51. One factor per mesh fixes it
//exactly, keeps Automation's own layout, and introduces no seams.
//
//Run BEFORE the merge, so each panel is corrected against its own geometry rather than pooled
//with every other panel sharing its material.
//How a part's uvs actually sit on it: the density in each direction, and how stretched its
//triangles are. Lifted out of the projection loop because one grain size has to be settled for a
//whole material before any part of it is touched.
//
//`mu` and `mv` are metres of surface per unit of u and of v. Their GEOMETRIC MEAN is the density
//Automation intended and is what gets kept; their ratio is not used, because two independently
//sorted medians no longer belong to the same triangle. The stretch is formed PER TRIANGLE, where
//the pairing is real, and returned twice - the typical one and the worst tenth. Those two
//separate sharply on a mesh whose mapping varies across itself, which is the case that hid a
//half-corrected material behind a healthy-looking average.
static void MeasurePartUVs(const AuExpKn5::MeshPart& part,
	float& mu, float& mv, float& median, float& p90)
{
	std::vector<float> perU, perV, ratio;

	const size_t tris = part.indices.size() / 3;
	const size_t step = tris > 400 ? tris / 400 : 1;

	for (size_t t = 0; t < tris; t += step)
	{
		const AuExpKn5::Vertex& a = part.vertices[part.indices[t * 3 + 0]];
		const AuExpKn5::Vertex& b = part.vertices[part.indices[t * 3 + 1]];
		const AuExpKn5::Vertex& c = part.vertices[part.indices[t * 3 + 2]];

		const float e1[3] = { b.px - a.px, b.py - a.py, b.pz - a.pz };
		const float e2[3] = { c.px - a.px, c.py - a.py, c.pz - a.pz };

		const float du1 = b.u - a.u, dv1 = b.v - a.v;
		const float du2 = c.u - a.u, dv2 = c.v - a.v;

		const float det = du1 * dv2 - du2 * dv1;

		if (det > -1e-12f && det < 1e-12f)
		{
			continue;
		}

		float tan[3], bit[3];

		for (int k = 0; k < 3; k++)
		{
			tan[k] = (dv2 * e1[k] - dv1 * e2[k]) / det;
			bit[k] = (du1 * e2[k] - du2 * e1[k]) / det;
		}

		const float lt = sqrtf(tan[0] * tan[0] + tan[1] * tan[1] + tan[2] * tan[2]);
		const float lb = sqrtf(bit[0] * bit[0] + bit[1] * bit[1] + bit[2] * bit[2]);

		if (lt > 1e-9f && lb > 1e-9f)
		{
			perU.push_back(lt);
			perV.push_back(lb);

			ratio.push_back(lt > lb ? lt / lb : lb / lt);
		}
	}

	if (perU.size() < 4)
	{
		return;
	}

	std::sort(perU.begin(), perU.end());
	std::sort(perV.begin(), perV.end());
	std::sort(ratio.begin(), ratio.end());

	mu = perU[perU.size() / 2];
	mv = perV[perV.size() / 2];

	median = ratio[ratio.size() / 2];
	p90 = ratio[(ratio.size() * 9) / 10];
}



void AuExpManager::SquareUpPerforationUVs()
{
	//0 leave alone, 1 a perforation mask, 2 a tiling grain whose uvs may be unusable
	std::map<int, int> kind;

	//ONE GRAIN SIZE PER MATERIAL, settled before anything is projected.
	//
	//Deriving it per PART let one wood trim come out at 0.6 cm on one piece and 3.4 cm on
	//another - the same material tiling five and a half times finer along part of its own
	//length. Automation's densities genuinely differ from piece to piece, so the median across
	//the material's qualifying parts is taken and every piece then shares it.
	std::map<int, float> grainRepeat;

	{
		std::map<int, std::vector<float> > seen;

		for (size_t p = 0; p < m_Model.parts.size(); p++)
		{
			const AuExpKn5::MeshPart& part = m_Model.parts[p];

			if (part.indices.size() < 3 || part.material < 0
				|| part.material >= (int)m_Model.materials.size())
			{
				continue;
			}

			const AuExpKn5::Material& mat = m_Model.materials[part.material];

			//A NORMAL MAP IS A PATTERN TOO, and needs the same sane uvs.
		//
		//(the artwork exemption below is DiffuseIsArtwork, shared with the decision further
		//down so a material cannot be judged a grain in one place and a picture in the other)
			//
			//This skipped anything without a DIFFUSE map, on the reasoning that a flat tint has no
			//pattern to square up. That is wrong whenever the pattern lives in the normal map: a
			//scratched metal body arrives as a flat dark tint plus a normal map carrying the
			//scratches, so it was skipped and kept Automation's own uvs - 1.9 repeats per metre,
			//the most stretched material on the car, against 7 for a grille and 115 for a lens.
			//A scratch pattern a metre across is a smooth panel, and that is how it looked in AC.
			//
			//The pass measures and rewrites UVS; what samples them afterwards does not matter.
			if (DiffuseIsPerforationMask(mat.diffuseTexture)
				|| (mat.diffuseTexture == nullptr && mat.normalTexture == nullptr)
				|| DiffuseIsArtwork(mat))
			{
				continue;
			}

			float mu = 0.0f, mv = 0.0f, median = 0.0f, p90 = 0.0f;

			MeasurePartUVs(part, mu, mv, median, p90);

			if (p90 >= 5.0f && mu > 1e-9f && mv > 1e-9f)
			{
				seen[part.material].push_back(sqrtf(mu * mv));
			}
		}

		for (std::map<int, std::vector<float> >::iterator it = seen.begin();
			it != seen.end(); ++it)
		{
			std::sort(it->second.begin(), it->second.end());
			grainRepeat[it->first] = it->second[it->second.size() / 2];
		}
	}

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		AuExpKn5::MeshPart& part = m_Model.parts[p];

		if (part.indices.size() < 3 || part.material < 0
			|| part.material >= (int)m_Model.materials.size())
		{
			continue;
		}

		int how = 0;

		std::map<int, int>::const_iterator known = kind.find(part.material);

		if (known != kind.end())
		{
			how = known->second;
		}
		else
		{
			const AuExpKn5::Material& mat = m_Model.materials[part.material];

			//A GRAIN IS THE SAME FAILURE AS A GRILLE. Interior wood came through with uv0
			//stretched 14 to 1 and uv1 40 to 1 - neither set usable - on a tileable map. The
			//method below already fixes exactly that; only the gate was too narrow.
			//
			//Two exemptions carry the safety. A material with NO diffuse map cannot have a
			//texture smeared, so its stretch is a red herring - and that is most of the worst
			//figures on these cars, the layered sponsor decals among them. And artwork is
			//exempt by the same opacity-map test the grain tint uses, because a picture has to
			//keep the mapping it was drawn for; stitching reads 15 to 1 on uv0 while its uv1
			//is already 1.06, so it is correctly mapped in the set it actually wants.
			//A PATTERN IN THE NORMAL MAP COUNTS TOO, and this line did not say so.
			//
			//The gate above already exempts only materials with NEITHER map, on the stated
			//reasoning that a scratched metal body is a flat tint plus a normal map carrying
			//the scratches - but this decision then demanded a DIFFUSE map before it would
			//re-project anything, so those materials fell through to "leave the uvs alone"
			//and kept whatever Automation sent.
			//
			//Measured on a shared car: `MI_BrushedSteel` has no diffuse, a normal map, and
			//uvs stretched 8.7 to 1 on uv0 and 26 to 1 on uv1 - neither set usable. It came
			//out as broad concentric bands instead of a brushed finish.
			how = DiffuseIsPerforationMask(mat.diffuseTexture) ? 1
				: (mat.diffuseTexture != nullptr && !DiffuseIsArtwork(mat)) ? 2
				: (mat.diffuseTexture == nullptr && mat.normalTexture != nullptr) ? 2
				: 0;

			kind[part.material] = how;
		}

		if (how == 0)
		{
			continue;
		}

		//THE PANEL'S OWN PLANE, area weighted so big faces decide it.
		float nx = 0.0f, ny = 0.0f, nz = 0.0f;

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const AuExpKn5::Vertex& a = part.vertices[part.indices[t + 0]];
			const AuExpKn5::Vertex& b = part.vertices[part.indices[t + 1]];
			const AuExpKn5::Vertex& c = part.vertices[part.indices[t + 2]];

			const float e1[3] = { b.px - a.px, b.py - a.py, b.pz - a.pz };
			const float e2[3] = { c.px - a.px, c.py - a.py, c.pz - a.pz };

			//Not normalised: the cross product's length IS twice the area, which is the
			//weight wanted
			nx += e1[1] * e2[2] - e1[2] * e2[1];
			ny += e1[2] * e2[0] - e1[0] * e2[2];
			nz += e1[0] * e2[1] - e1[1] * e2[0];
		}

		const float nl = sqrtf(nx * nx + ny * ny + nz * nz);

		if (nl < 1e-9f)
		{
			continue;
		}

		const float n[3] = { nx / nl, ny / nl, nz / nl };

		//An in-plane axis. Start from whichever world axis is least parallel to the normal,
		//so the frame never collapses.
		float ref[3] = { 1.0f, 0.0f, 0.0f };

		if (fabsf(n[0]) > fabsf(n[1]) && fabsf(n[0]) > fabsf(n[2]))
		{
			ref[0] = 0.0f; ref[1] = 1.0f;
		}

		const float d = ref[0] * n[0] + ref[1] * n[1] + ref[2] * n[2];

		float T[3] = { ref[0] - d * n[0], ref[1] - d * n[1], ref[2] - d * n[2] };

		const float tl = sqrtf(T[0] * T[0] + T[1] * T[1] + T[2] * T[2]);

		if (tl < 1e-6f)
		{
			continue;
		}

		T[0] /= tl; T[1] /= tl; T[2] /= tl;

		const float B[3] =
		{
			n[1] * T[2] - n[2] * T[1],
			n[2] * T[0] - n[0] * T[2],
			n[0] * T[1] - n[1] * T[0]
		};

		float before = 0.0f, spread = 0.0f, mu = 0.0f, mv = 0.0f;

		MeasurePartUVs(part, mu, mv, before, spread);

		if (!(mu > 1e-9f) || !(mv > 1e-9f))
		{
			continue;
		}

		//A GRILLE IS ALWAYS RE-PROJECTED, because its pattern has a real hole size that
		//Automation's uvs do not carry. A GRAIN ONLY WHEN IT IS ACTUALLY BROKEN.
		//
		//Judged on the TAIL, not the typical triangle. The wood this was built for scored 6.0
		//median against 55.9 at the ninth decile: parts of it sat under a median-based
		//threshold, were skipped, and got merged back in beside the parts that were fixed, so
		//the material came out half-corrected and still visibly wrong.
		//A BRUSHED FINISH IS ALWAYS RE-PROJECTED, for the same reason a grille is: what
		//happens below is not a repair of its uvs but an imposition on them. Skipping the
		//materials whose uvs measure fine would skip exactly the ones already carrying a
		//sane projection - and leave them isotropic, which is the thing being fixed.
		if (how == 2 && spread < 5.0f
			&& !AuExpKn5::IsBrushedFinish(m_Model.materials[part.material].name))
		{
			continue;
		}


		//AUTOMATION'S OWN HOLE SIZE, KEPT.
		//
		//This used to tile at a fixed 2 cm pitch - a number chosen to suit one car's hood
		//grille and far too coarse for a car whose grille is a fine screen, where it drew big
		//hexagons across a bumper and looked like the grille was clipping the headlights.
		//It was not clipping; the holes were simply four times too big.
		//
		//The size was never ours to choose. Automation's uvs are wrong in DIRECTION and in
		//ASPECT, not in area - so take the geometric mean of the two densities, which is the
		//density it intended, and change only the two things that are actually broken.
		//
		//The pattern's hole count cancels out: both densities are measured through the same
		//texture. It is still counted, but only for the report.
		//A FIXED HOLE PITCH, in metres.
		//
		//Deriving it from the geometric mean of Automation's two uv densities is defensible -
		//its uvs are wrong in direction and in aspect, not in area - but it came out visibly
		//too FINE in game, while this figure was approved on the car before it. A number that
		//looks right beats a derivation that does not.
		const float HOLE_PITCH = 0.02f;

		const int holes = HolesPerRepeat(m_Model.materials[part.material].diffuseTexture);

		//A GRAIN HAS NO PHYSICAL SIZE TO ANCHOR TO. A grille does - its holes are a real 2 cm
		//across - but nothing says how big a wood grain's repeat should be, so the density
		//Automation intended is kept and only the aspect and the rotation change. That is the
		//geometric mean of the two measured densities: one uv unit then covers sqrt(mu * mv)
		//metres, so the area per unit square comes out exactly as it went in.
		//
		//Taken from the material rather than from this part, so one trim piece cannot tile at
		//two different sizes along its own length.
		//
		//AND DOUBLED, because the geometric mean is biased fine. It is the right answer only
		//if Automation's corruption preserved area - one axis up by k, the other down by k. If
		//one axis was already correct and only the other moved, the mean sits root k too fine,
		//and nothing in the uvs distinguishes those two cases. This is the second time it has
		//come out too fine: the grille path hit it and retreated to a fixed hole pitch, which
		//is only possible there because a hole has a real size. A grain has no anchor, so the
		//bias is corrected instead - an interior wood was settled by eye at exactly twice the
		//derived figure, 40.2 cm against 20.1.
		//
		//Two, because two is what one measurement supports. It corrects the ESTIMATOR, so it
		//applies to every grain rather than to wood in particular.
		const float GRAIN_BIAS = 2.0f;

		const float grain = grainRepeat.count(part.material)
			? grainRepeat[part.material] : sqrtf(mu * mv);

		const float repeat = how == 1 ? (float)holes * HOLE_PITCH : grain * GRAIN_BIAS;

		const float scale = 1.0f / repeat;

		//A BRUSHED FINISH IS THE ONE GRAIN THAT MUST NOT COME OUT SQUARE.
		//
		//Everything above this point works to make a tiling pattern isotropic again, which
		//is right for wood and for a carbon weave: Automation hands over uvs stretched by
		//some arbitrary factor and the repair is to undo it. A brushed, machined or anodised
		//surface is the exact opposite case. Automation ships those as an ISOTROPIC NOISE map
		//and produces the grain by stretching it along one axis with the uvs, so the stretch
		//is not corruption to be undone - it is the finish.
		//
		//Squaring it destroyed exactly that. Measured on the Deus Can Am's MI_BrushedSteel
		//normal map against ks_alfa_romeo_gta's Metal_Brushed_NM, at the same amplitude:
		//
		//                          per-pixel variation
		//                          across      along     ratio
		//    Kunos brushed          0.34       23.89      0.02     streaks
		//    ours                  26.07       24.29      1.05     noise
		//
		//Same roughness, opposite structure. Directional streaks stretch a highlight into a
		//sheen, which is what makes brushed metal look shiny; isotropic speckle at the same
		//amplitude scatters that highlight in every direction, which is what made it read as
		//bright but flat and sandblasted.
		//
		//So v is tiled coarsely against u, which stretches the noise along one world axis and
		//turns it back into a grain. TWENTY is chosen to sit an order of magnitude inside
		//Kunos' own ratio rather than to match it: theirs is a texture authored as streaks and
		//ours is noise being stretched into them, and stretching noise too far reads as
		//scratches rather than a finish. The direction follows the box-map axis, which is not
		//the real brush direction on a wheel - nothing in the data says what that is - but a
		//grain running the wrong way is a finish, and speckle is not.
		const float GRAIN_STRETCH = 20.0f;

		//how == 2 only: a grille's holes have to line up across the panel, and stretching one
		//axis of a hole pattern would shear it. No perforation mask is named as a brushed
		//finish today, so this guard costs nothing and stops that becoming a surprise.
		const float scaleV = (how == 2
			&& AuExpKn5::IsBrushedFinish(m_Model.materials[part.material].name))
			? scale / GRAIN_STRETCH
			: scale;

		//PROJECTED, not scaled. Scaling one axis fixes stretch and leaves ROTATION alone -
		//and on a rotated frame it shears the pattern instead of squaring it, which is what
		//the first attempt at this did.
		for (size_t v = 0; v < part.vertices.size(); v++)
		{
			AuExpKn5::Vertex& vert = part.vertices[v];

			const float px = vert.px, py = vert.py, pz = vert.pz;

			if (how == 1)
			{
				//ONE PLANE FOR THE WHOLE PANEL. A grille is flat and its holes have to line up
				//across it, so a single frame is the point rather than a limitation.
				vert.u = (px * T[0] + py * T[1] + pz * T[2]) * scale;
				vert.v = (px * B[0] + py * B[1] + pz * B[2]) * scaleV;
			}
			else
			{
				//BOX-MAPPED, because a trim piece is not a panel. Its broad face and its narrow
				//returns stand at right angles to each other, and one plane collapses whichever
				//of them it is not aligned with - the wood this was built for came out at
				//anisotropy 82, which is a triangle at 89 degrees to its own projection.
				//
				//Each vertex takes the axis pair its own normal points least along. The worst
				//a face can then do is sit at 45 degrees and stretch by root two, and no
				//direction can collapse at all. Vertex normals rather than face normals: a hard
				//edge already carries split vertices, so the frame changes exactly where the
				//surface does and holds together everywhere else.
				const float ax = fabsf(vert.nx);
				const float ay = fabsf(vert.ny);
				const float az = fabsf(vert.nz);

				if (ax >= ay && ax >= az)
				{
					vert.u = pz * scale;
					vert.v = py * scaleV;
				}
				else if (ay >= az)
				{
					vert.u = px * scale;
					vert.v = pz * scaleV;
				}
				else
				{
					vert.u = px * scale;
					vert.v = py * scaleV;
				}
			}
		}

		if (how == 1)
		{
			m_PerforationMeshesFixed++;

			if (before > m_PerforationWorstStretch)
			{
				m_PerforationWorstStretch = before;
			}
		}
		else
		{
			m_GrainMeshesFixed++;

			//Named, because which materials this touched is the whole question
			if (m_GrainNote.find(std::wstring(L"    ")
				+ std::wstring(m_Model.materials[part.material].name.begin(),
					m_Model.materials[part.material].name.end()) + L" ")
				== std::wstring::npos)
			{
				wchar_t note[256];

				swprintf_s(note, L"    %S was stretched %.1f to 1 on the typical triangle and"
					L" %.1f to 1 on the worst tenth, re-projected onto its own plane repeating"
					L" every %.1f cm\n",
					m_Model.materials[part.material].name.c_str(), before, spread,
					repeat * 100.0f);

				m_GrainNote += note;
			}
		}
	}
}


//WELD AWAY DETAIL NOBODY CAN SEE.
//
//Automation tessellates a fixture at editor detail regardless of the size it is finally
//placed at, so a badge shrunk to seven centimetres keeps a body panel's triangle budget.
//Measured on the Basedworks: one mesh carried 91,225 triangles inside a 6.8 x 9.3 x 8.9 cm
//box - checked, and they are real triangles, neither degenerate nor duplicated. A quarter of
//that car has edges under a millimetre, and those triangles cover 0.0% of its surface. The
//same figure on a stock Abarth is 0.4%.
//
//THE UNIT THAT MAKES THIS MEASURABLE IS TRIANGLES PER SQUARE METRE OF SURFACE, not a total.
//A total cannot tell an honestly large car from an over-detailed one: ours run 1,900 to
//10,500 per square metre against 1,459 for an Abarth and 2,160 for an Audi R8 LMS, and the
//180T has LESS surface than an Abarth with five times the triangles. Two of our cars are
//already at the stock rate, so a flat triangle target would damage them for nothing. This
//removes detail below a fixed SIZE instead, and therefore does nothing to a mesh with none:
//measured, it takes 34% off the Basedworks and 7% off the Longtail.
//
//MERGES ARE CONSTRAINED TO CONNECTED SURFACE, and that is the whole trick rather than a
//refinement. A plain grid weld joins whatever shares a cell, which on a thin fixture means
//welding its front face to its back and punching it flat. Audited before this was written:
//19 to 36 per cent of merges at 1-2 mm joined surfaces with no edge between them.
//
//Requiring an edge costs NOTHING - the triangle counts come out identical either way -
//because a triangle's own three corners are always edge-connected, so the constraint can
//never block a collapse that was going to happen, only a fusion of two unrelated surfaces.
//FIXTURES WHOSE DETAIL IS THE POINT, and which the weld therefore has no business touching.
//
//Simplification removes geometry below a fixed SIZE, which is exactly right for a badge that
//Automation tessellated at body-panel density and exactly wrong for lettering, where the size of
//the detail IS the content. Dashboard text came out mangled: a weld distance of a millimetre or
//two is a good fraction of a letter stroke, so the strokes merge into each other.
//
//No geometric test separates the two honestly. An over-tessellated badge and a line of text are
//both small, both finely divided, and both have edges well under a millimetre - the very measure
//that identifies the badge. So the distinction is made by FIXTURE TYPE, which the car states.
//
//IT COSTS ALMOST NOTHING. Measured over two exported cars: interior fixtures are 3.7% of the
//triangles and text 2.8%, so protecting all of them leaves 93.5% still being simplified. The
//pass takes 34% off a heavy car, and it keeps taking it.
static bool IsDetailCritical(const std::string& name)
{
	static const char* const KINDS[] =
	{
		"EFT_EDITTEXT",      //lettering the user typed
		"EFT_BADGE_TEXT",    //ditto, on a badge
		"EFT_NUMBER_PLATE",  //ditto, on a plate
		"EFT_INTERIOR",      //dials, switchgear, anything read at arm's length
	};

	for (size_t k = 0; k < sizeof(KINDS) / sizeof(KINDS[0]); k++)
	{
		if (name.find(KINDS[k]) != std::string::npos)
		{
			return true;
		}
	}

	return false;
}

void AuExpManager::SimplifyParts()
{
	if (m_MeshDetail <= 0.0f)
	{
		return;
	}

	const float inv = 1.0f / m_MeshDetail;

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		AuExpKn5::MeshPart& part = m_Model.parts[p];

		if (part.indices.size() < 3 || part.vertices.empty())
		{
			continue;
		}

		if (!m_SimplifyAll && IsDetailCritical(part.name))
		{
			m_SimplifyProtected += (unsigned int)(part.indices.size() / 3);
			continue;
		}

		m_SimplifyBefore += (unsigned int)(part.indices.size() / 3);

		//WELD BY POSITION FIRST. kn5 splits a vertex wherever a uv or a normal changes, so
		//without this a seam reads as two unconnected surfaces and nothing across it can
		//collapse. This is the same trap that made every mesh on a car read as open in
		//IsSealedSolid. A hundredth of a millimetre is finer than any seam and coarser than
		//the float noise between two copies of one corner.
		std::map<std::tuple<int, int, int>, int> weld;
		std::vector<int> welded(part.vertices.size(), 0);

		for (size_t i = 0; i < part.vertices.size(); i++)
		{
			const std::tuple<int, int, int> key(
				(int)lroundf(part.vertices[i].px * 100000.0f),
				(int)lroundf(part.vertices[i].py * 100000.0f),
				(int)lroundf(part.vertices[i].pz * 100000.0f));

			const std::map<std::tuple<int, int, int>, int>::iterator found = weld.find(key);

			if (found == weld.end())
			{
				const int at = (int)weld.size();
				weld[key] = at;
				welded[i] = at;
			}
			else
			{
				welded[i] = found->second;
			}
		}

		const size_t weldedCount = weld.size();

		//Which welded vertices a triangle edge actually joins
		std::vector<std::set<int> > adjacent(weldedCount);

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const int v[3] = { welded[part.indices[t]],
							   welded[part.indices[t + 1]],
							   welded[part.indices[t + 2]] };

			for (int e = 0; e < 3; e++)
			{
				const int a = v[e];
				const int b = v[(e + 1) % 3];

				if (a != b)
				{
					adjacent[a].insert(b);
					adjacent[b].insert(a);
				}
			}
		}

		std::vector<float> wx(weldedCount, 0.0f);
		std::vector<float> wy(weldedCount, 0.0f);
		std::vector<float> wz(weldedCount, 0.0f);

		for (size_t i = 0; i < part.vertices.size(); i++)
		{
			wx[welded[i]] = part.vertices[i].px;
			wy[welded[i]] = part.vertices[i].py;
			wz[welded[i]] = part.vertices[i].pz;
		}

		std::map<std::tuple<int, int, int>, std::vector<int> > cells;

		for (size_t w = 0; w < weldedCount; w++)
		{
			//floorf before the cast: truncation toward zero would make the two cells either
			//side of the origin into one cell of twice the width
			const std::tuple<int, int, int> key(
				(int)floorf(wx[w] * inv),
				(int)floorf(wy[w] * inv),
				(int)floorf(wz[w] * inv));

			cells[key].push_back((int)w);
		}

		//Within one cell, walk the edges. Each connected piece of surface in the cell
		//becomes one vertex; two pieces that merely pass through the same cell stay apart.
		std::vector<int> cluster(weldedCount, -1);
		int clusters = 0;

		for (std::map<std::tuple<int, int, int>, std::vector<int> >::const_iterator it
			= cells.begin(); it != cells.end(); ++it)
		{
			const std::vector<int>& members = it->second;
			const std::set<int> here(members.begin(), members.end());

			for (size_t m = 0; m < members.size(); m++)
			{
				if (cluster[members[m]] >= 0)
				{
					continue;
				}

				std::vector<int> stack;
				stack.push_back(members[m]);
				cluster[members[m]] = clusters;

				while (!stack.empty())
				{
					const int at = stack.back();
					stack.pop_back();

					for (std::set<int>::const_iterator n = adjacent[at].begin();
						n != adjacent[at].end(); ++n)
					{
						if (here.count(*n) != 0 && cluster[*n] < 0)
						{
							cluster[*n] = clusters;
							stack.push_back(*n);
						}
					}
				}

				clusters++;
			}
		}

		//A COLLAPSE MAY SLIDE A VERTEX ALONG ITS SURFACE, NEVER OFF IT.
		//
		//Reported as z-fighting between fixtures, only with the weld on. Each part is simplified
		//on its own, and the survivor sits at its cluster's average - which on a flat or gently
		//curved patch stays on the surface, but on a raised edge, a chamfer or a thin relief
		//pulls the surface in toward the middle of the feature. Automation layers fixtures a
		//fraction of a millimetre apart (a vent on a panel, trim over a grille), so moving one
		//of them even that far through the other is enough to make the two fight.
		//
		//So each ORIGINAL vertex is measured along its OWN normal: how far the average would push
		//it off its surface. Sliding across the surface is what simplification is, and is left
		//free; beyond a twentieth of a millimetre out of it, the cluster is not collapsed at all.
		//That is below the gap between layered fixtures, and far above the deviation a smooth
		//patch shows at a 2 mm weld (a 50 mm radius bows 0.02 mm across a cell).
		{
			const float OFF_SURFACE = 0.00005f;

			std::vector<double> ax((size_t)clusters, 0.0), ay((size_t)clusters, 0.0),
				az((size_t)clusters, 0.0);
			std::vector<int> members((size_t)clusters, 0);

			for (size_t w = 0; w < weldedCount; w++)
			{
				ax[cluster[w]] += wx[w];
				ay[cluster[w]] += wy[w];
				az[cluster[w]] += wz[w];
				members[cluster[w]]++;
			}

			std::vector<unsigned char> refused((size_t)clusters, 0);

			for (size_t i = 0; i < part.vertices.size(); i++)
			{
				const int c = cluster[welded[i]];

				if (members[c] < 2 || refused[c])
				{
					continue;
				}

				const AuExpKn5::Vertex& v = part.vertices[i];
				const float dx = (float)(ax[c] / members[c]) - v.px;
				const float dy = (float)(ay[c] / members[c]) - v.py;
				const float dz = (float)(az[c] / members[c]) - v.pz;
				const float nl = sqrtf(v.nx * v.nx + v.ny * v.ny + v.nz * v.nz);

				if (nl > 1e-6f && fabsf((dx * v.nx + dy * v.ny + dz * v.nz) / nl) > OFF_SURFACE)
				{
					refused[c] = 1;
				}
			}

			//A refused cluster falls back to one cluster per welded vertex: nothing in it moves
			//and no triangle in it collapses.
			std::vector<unsigned char> reused((size_t)clusters, 0);

			for (size_t w = 0; w < weldedCount; w++)
			{
				const int c = cluster[w];

				if (!refused[c])
				{
					continue;
				}

				if (!reused[c])
				{
					reused[c] = 1;
					m_SimplifyHeld++;
				}
				else
				{
					cluster[w] = clusters++;
				}
			}
		}

		//A triangle whose three corners no longer land on three different clusters has no
		//area left to draw. Worked out BEFORE anything is moved, so a part that would
		//vanish entirely can be left exactly as it arrived.
		std::vector<unsigned short> kept;
		kept.reserve(part.indices.size());

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const int a = cluster[welded[part.indices[t]]];
			const int b = cluster[welded[part.indices[t + 1]]];
			const int c = cluster[welded[part.indices[t + 2]]];

			if (a != b && b != c && a != c)
			{
				kept.push_back(part.indices[t]);
				kept.push_back(part.indices[t + 1]);
				kept.push_back(part.indices[t + 2]);
			}
		}

		//A fixture smaller than the grid would otherwise be deleted rather than simplified.
		//Keeping it whole is the right answer: it is small enough that it costs nothing.
		if (kept.size() < 3)
		{
			m_SimplifyAfter += (unsigned int)(part.indices.size() / 3);
			continue;
		}

		//The survivor sits at the average of what it replaces, which leaves a collapsed
		//patch on the surface instead of snapping it out to a grid line.
		std::vector<float> sx((size_t)clusters, 0.0f);
		std::vector<float> sy((size_t)clusters, 0.0f);
		std::vector<float> sz((size_t)clusters, 0.0f);
		std::vector<int> count((size_t)clusters, 0);

		for (size_t w = 0; w < weldedCount; w++)
		{
			sx[cluster[w]] += wx[w];
			sy[cluster[w]] += wy[w];
			sz[cluster[w]] += wz[w];
			count[cluster[w]]++;
		}

		//EVERY ORIGINAL VERTEX IS KEPT AND MOVED, rather than one vertex emitted per
		//cluster. The two copies of a uv seam share a position and therefore a cluster, and
		//collapsing them into one would fuse the seam and smear the texture across it.
		for (size_t i = 0; i < part.vertices.size(); i++)
		{
			const int c = cluster[welded[i]];

			if (count[c] > 1)
			{
				part.vertices[i].px = sx[c] / (float)count[c];
				part.vertices[i].py = sy[c] / (float)count[c];
				part.vertices[i].pz = sz[c] / (float)count[c];
			}
		}

		part.indices.swap(kept);
		m_SimplifyAfter += (unsigned int)(part.indices.size() / 3);

		//Drop the vertices nothing points at any more. Without this the triangles go and
		//every vertex stays, which is most of the file size and all of the vertex cap.
		std::vector<int> moved(part.vertices.size(), -1);
		std::vector<AuExpKn5::Vertex> packed;
		packed.reserve(part.vertices.size());

		for (size_t i = 0; i < part.indices.size(); i++)
		{
			const unsigned short old = part.indices[i];

			if (moved[old] < 0)
			{
				moved[old] = (int)packed.size();
				packed.push_back(part.vertices[old]);
			}

			part.indices[i] = (unsigned short)moved[old];
		}

		part.vertices.swap(packed);
	}
}


//THE INSTANCE NUMBER OUT OF A FIXTURE MESH NAME, or -1 if it is not a fixture mesh.
//
//Found by SCANNING rather than by counting underscores from either end, because two real name
//shapes defeat counting and both are common:
//
//    FX_EFixtureType__EFT_NUMBER_PLATE_73_0     the TYPE itself contains underscores
//    FX_EFixtureType__EFT_EDITTEXT_32_0_BACK    a suffix follows the numbers
//
//The first version of this took the group before the LAST underscore and so read "0" instead of
//32 on the second shape - and a whole conclusion was drawn from the count it produced. A type
//never begins with a digit ("3D" is a type and not a number), so the first ALL-DIGIT token after
//`EFT_` is the one, and whatever follows is a sub-index or a suffix.
static int FixtureMeshIndex(const std::string& name)
{
	const size_t eft = name.find("EFT_");

	if (eft == std::string::npos)
	{
		return -1;
	}

	for (size_t at = eft + 4; at < name.size(); )
	{
		const size_t end = name.find('_', at);
		const size_t stop = (end == std::string::npos) ? name.size() : end;
		const std::string token = name.substr(at, stop - at);

		if (!token.empty() && token.find_first_not_of("0123456789") == std::string::npos)
		{
			return atoi(token.c_str());
		}

		if (end == std::string::npos)
		{
			break;
		}

		at = end + 1;
	}

	return -1;
}


//TURNING A `~prop:` MARKER'S LIST POSITION INTO A MESH INDEX.
//
//The two sides describe the same fixtures in the SAME ORDER and disagree about nothing except how
//many meshes each one produced. Measured on a test car, laying the lists against each other by
//type:
//
//    HEADLIGHT   1 fixture  -> 4 meshes
//    HEADLIGHT   1 fixture  -> 2 meshes
//    TAILLIGHT   2 fixtures -> 8 meshes
//    INTERIOR    8 fixtures -> 8 meshes
//
//So a fixture makes one, two or four, and NOTHING in the fixture list says which - which is why
//three attempts at counting instances all failed. The first appeared to work only because it was
//checked on a 351-fixture car where the errors cancelled (574 predicted against 573 seen); the
//same rule on a 65-fixture car predicted 89 against 95.
//
//WHAT IS RELIABLE IS THE ORDER. Both sequences run the same way, so the lists are walked together
//in RUNS OF ONE TYPE. Where a run holds the same number on both sides the mapping is exact, one
//to one - and that is the case that matters, because a dashboard's gauges are a row of INTERIOR
//fixtures and land in a run like that. Where the counts differ the position is placed
//proportionally, which is the best available answer and still lands inside the right run.
//THE OTHER HALF OF A MIRRORED FIXTURE: the mesh sitting where this one does, reflected across
//the car's centreline. Automation lists such a fixture ONCE and hands over two meshes, so the
//list can never name the second - but the two placements are exact reflections of each other,
//which identifies it without any counting.
//
//A fixture on the centreline reflects onto itself; those are excluded by the mirror test in the
//script, so anything reaching here is genuinely off-centre.
int AuExpManager::MirrorOfMesh(int mesh) const
{
	const std::map<int, MeshPlace>::const_iterator at = m_MeshPlaces.find(mesh);

	if (at == m_MeshPlaces.end())
	{
		return -1;
	}

	int best = -1;
	float bestDistance = 0.0f;

	for (std::map<int, MeshPlace>::const_iterator it = m_MeshPlaces.begin();
		it != m_MeshPlaces.end(); ++it)
	{
		if (it->first == mesh || m_FixtureKinds.find(it->first) == m_FixtureKinds.end())
		{
			continue;
		}

		const float dx = it->second.x + at->second.x;
		const float dy = it->second.y - at->second.y;
		const float dz = it->second.z - at->second.z;

		const float distance = sqrtf(dx * dx + dy * dy + dz * dz);

		if (best < 0 || distance < bestDistance)
		{
			best = it->first;
			bestDistance = distance;
		}
	}

	//A reflection is exact, so anything but a very close match means there is no twin.
	return (best >= 0 && bestDistance < 1.0f) ? best : -1;
}

//What the alignment's pitch does to one fixture-list point (centimetres, y up, z forward), in
//metres. The vertical offset at the origin is not in it - that is m_AlignmentResidual, which the
//camera fix already weighs against the body offset - only the turn, and the fore-and-aft offset
//that comes with the turn. Zero on a level car, so nothing that was right moves.
void AuExpManager::AlignmentPitchShift(const AuCarExpVector& p, float& dy, float& dz) const
{
	dy = 0.0f;
	dz = 0.0f;

	if (!m_AlignmentByPosition || fabsf(m_AlignmentPitch) < 0.2f * 3.14159265f / 180.0f)
	{
		return;
	}

	const float c = cosf(m_AlignmentPitch), s = sinf(m_AlignmentPitch);

	dy = (p.z * s + p.y * c - p.y) * 0.01f;
	dz = (p.z * c - p.y * s + m_AlignmentAlong - p.z) * 0.01f;
}

void AuExpManager::BuildFixtureAlignment()
{
	m_FixtureAlignment.clear();
	m_AlignmentByPosition = false;
	m_AlignmentResidual = 0.0f;
	m_AlignmentPitch = 0.0f;
	m_AlignmentAlong = 0.0f;
	m_AlignmentPlaces = 0;
	m_AlignmentListHasPositions = false;

	if (m_FixtureTypeList.empty() || m_FixtureKinds.empty())
	{
		return;
	}

	//The mesh side in index order, which is the order Automation handed them over in.
	std::vector<int> meshIndex;
	std::vector<std::string> meshType;

	for (std::map<int, std::string>::const_iterator it = m_FixtureKinds.begin();
		it != m_FixtureKinds.end(); ++it)
	{
		meshIndex.push_back(it->first);
		meshType.push_back(it->second);
	}

	//EACH MESH'S OWN PLACEMENT AND SIZE, from the matrix and bounding box it was captured with.
	//Sub-meshes share an index and a matrix, so the first one seen stands for all of them.
	//Kept by PlaceFixtures before it emptied its own list - see the note there.
	const std::map<int, MeshPlace>& meshAt = m_MeshPlaces;

	//THE SCRIPT SIDE, now `KIND [M] x y z`.
	std::vector<AlignEntry> list;
	bool everyOneHasAPosition = true;

	for (size_t f = 0; f < m_FixtureTypeList.size(); f++)
	{
		AlignEntry entry;
		entry.mirrored = false;
		entry.hasPos = false;
		entry.x = entry.y = entry.z = 0.0f;

		const std::string& line = m_FixtureTypeList[f];
		std::vector<std::string> token;
		size_t at = 0;

		while (at < line.size())
		{
			const size_t space = line.find(' ', at);
			const size_t stop = (space == std::string::npos) ? line.size() : space;

			if (stop > at)
			{
				token.push_back(line.substr(at, stop - at));
			}

			at = (space == std::string::npos) ? line.size() : space + 1;
		}

		if (token.empty())
		{
			everyOneHasAPosition = false;
			list.push_back(entry);
			continue;
		}

		entry.kind = token[0];

		size_t next = 1;

		if (token.size() > 1 && token[1] == "M")
		{
			entry.mirrored = true;
			next = 2;
		}

		if (token.size() >= next + 3)
		{
			entry.hasPos = true;
			entry.x = (float)atof(token[next].c_str());
			entry.y = (float)atof(token[next + 1].c_str());
			entry.z = (float)atof(token[next + 2].c_str());
		}
		else
		{
			everyOneHasAPosition = false;
		}

		list.push_back(entry);
	}

	//THE LONGEST ORDER-PRESERVING SET OF PAIRS THAT SIT IN THE SAME PLACE.
	//
	//Worked out offline from both lists dumped in full, and verified against a car whose five
	//named fixtures were already known: 5 of 5, and 348 of 351 on the other car. Five earlier
	//rules were each inferred from one number in the report and each failed on the next car;
	//this one was checked against the whole of both before it was written.
	//
	//WHY POSITION ALONE IS NOT ENOUGH. A dial face and its needle are two separate fixtures at
	//exactly the same spot - fixtures 59 and 60 of the test car are both at (0, 34.966, 47.851)
	//to three decimals - and they hand over two meshes at that same spot, telling apart only by
	//size. Nothing local can say which is which, so ORDER has to.
	//
	//WHY ORDER ALONE IS NOT ENOUGH EITHER. The two lists are the same order but not the same
	//length: a fixture makes one, two or no meshes. Every attempt to walk them in step had to
	//guess which, and that guess is what has failed here five times.
	//
	//WHY NOT GREEDY. Walking forward and taking the first mesh that sits in the right place is
	//most of the way there and resolved 63 of 65 on the small car - but on the big one a single
	//fixture matching a coincidental duplicate dragged the pointer past everything after it,
	//leaving 220 of 351 and the steering wheel unfound. Asking instead for the LARGEST set of
	//matches that keeps both lists in order cannot take that bait: one bad local pairing would
	//cost more than it gains.
	//
	//THE VERTICAL OFFSET IS MEASURED, NOT ASSUMED. The fixture list and the mesh matrices use
	//the same datum sideways and fore-and-aft - they agree to a tenth of a millimetre - but
	//differ vertically by a constant per car: 15.7 cm on one, 73.2 cm on the other. Rather than
	//work out which datum that is, it is read off the data as the commonest difference among
	//pairs that already agree in the other two.
	//THE GUARD'S TWO HALVES, for the report - declared for exactly this and never set until
	//2026-11-30, so a failed match always read "0 mesh placements kept, list positions MISSING"
	//whichever half had actually stopped it.
	m_AlignmentPlaces = (int)meshAt.size();
	m_AlignmentListHasPositions = everyOneHasAPosition;

	if (everyOneHasAPosition && !meshAt.empty())
	{
		std::vector<int> placeIndex;
		std::vector<const MeshPlace*> place;

		for (std::map<int, MeshPlace>::const_iterator it = meshAt.begin();
			it != meshAt.end(); ++it)
		{
			placeIndex.push_back(it->first);
			place.push_back(&it->second);
		}

		//THE LIST CAN ALSO COME OVER TILTED. Reported 2026-12-17: none of a car's moving fixtures
		//moved - its active wing included - and the report said 1 of 193 positions resolved, at a
		//datum of -32.9 cm where every other car reads +2 to +46. That car carries 2.1 degrees of
		//rake (rear tyres 10 cm bigger in radius), and its fixture list arrives in the RAKED frame
		//while the meshes arrive level: the fore-and-aft gap between pairs grew with height and
		//the vertical gap with length (2.0 cm and 24.2 cm at one end, 5.8 cm and 21.5 cm at the
		//wing). A shift alone cannot line that up, and the old tally - which only counted pairs
		//within 2 mm fore and aft - found nothing real to count.
		//
		//So the vote is over the whole rigid transform in the side plane: a pitch, then the
		//commonest fore-and-aft and vertical offsets among pairs that agree sideways (which pitch
		//does not touch). Searched coarse then fine, from level outwards, so a level car keeps
		//pitch 0 unless a tilt wins outright. Checked offline on the reports' own lists: that car
		//2.25 degrees and 185 of 193; a level car of the same day 0.05 degrees and 75 of 75.
		struct Candidate
		{
			size_t f, k;
		};

		std::vector<Candidate> candidates;

		for (size_t f = 0; f < list.size(); f++)
		{
			for (size_t k = 0; k < place.size(); k++)
			{
				if (fabsf(place[k]->x - list[f].x) < 0.2f)
				{
					candidates.push_back({ f, k });
				}
			}
		}

		float pitch = 0.0f, lift = 0.0f, along = 0.0f;
		int most = 0;

		auto vote = [&](float tryPitch)
		{
			const float c = cosf(tryPitch), s = sinf(tryPitch);
			std::unordered_map<unsigned long long, int> tally;
			tally.reserve(candidates.size());

			for (size_t i = 0; i < candidates.size(); i++)
			{
				const AlignEntry& e = list[candidates[i].f];
				const MeshPlace& m = *place[candidates[i].k];
				const long long a = (long long)floorf((m.z - (e.y * c - e.z * s)) * 2.0f + 0.5f);
				const long long b = (long long)floorf((m.y - (e.y * s + e.z * c)) * 2.0f + 0.5f);
				const int n = ++tally[((unsigned long long)(a & 0xFFFFFFFFLL) << 32)
					| (unsigned long long)(b & 0xFFFFFFFFLL)];

				if (n > most)
				{
					most = n;
					pitch = tryPitch;
					along = (float)a * 0.5f;
					lift = (float)b * 0.5f;
				}
			}
		};

		const float DEGREE = 3.14159265f / 180.0f;

		//0, +0.25, -0.25, +0.5 ... out to 6 degrees, then 0.05 steps around the winner
		for (int s = 0; s <= 48; s++)
		{
			vote((float)(((s + 1) / 2) * ((s & 1) ? 1 : -1)) * 0.25f * DEGREE);
		}

		const float coarse = pitch;

		for (int s = 1; s <= 8; s++)
		{
			vote(coarse + (float)(((s + 1) / 2) * ((s & 1) ? 1 : -1)) * 0.05f * DEGREE);
		}

		//The bins are half a centimetre; the winning bin's own pairs say where in it the
		//offsets really are, which is what the old 1 mm tally gave a level car.
		{
			const float c = cosf(pitch), s = sinf(pitch);
			double sumA = 0.0, sumB = 0.0;
			int n = 0;

			for (size_t i = 0; i < candidates.size(); i++)
			{
				const AlignEntry& e = list[candidates[i].f];
				const MeshPlace& m = *place[candidates[i].k];
				const float a = m.z - (e.y * c - e.z * s);
				const float b = m.y - (e.y * s + e.z * c);

				if (fabsf(a - along) <= 0.25f && fabsf(b - lift) <= 0.25f)
				{
					sumA += a;
					sumB += b;
					n++;
				}
			}

			if (n > 0)
			{
				along = (float)(sumA / n);
				lift = (float)(sumB / n);
			}
		}

		m_AlignmentResidual = lift;
		m_AlignmentPitch = pitch;
		m_AlignmentAlong = along;

		//Every list entry carried into the meshes' frame once, for both passes below
		std::vector<float> listL(list.size()), listV(list.size());

		{
			const float c = cosf(pitch), s = sinf(pitch);

			for (size_t f = 0; f < list.size(); f++)
			{
				listL[f] = list[f].y * c - list[f].z * s + along;
				listV[f] = list[f].y * s + list[f].z * c + lift;
			}
		}

		const size_t F = list.size();
		const size_t M = place.size();
		const float TOLERANCE = 1.0f;

		std::vector<unsigned char> fits(F * M, 0);

		for (size_t f = 0; f < F; f++)
		{
			for (size_t k = 0; k < M; k++)
			{
				if (fabsf(place[k]->x - list[f].x) < TOLERANCE
					&& fabsf(place[k]->z - listL[f]) < TOLERANCE
					&& fabsf(place[k]->y - listV[f]) < TOLERANCE)
				{
					fits[f * M + k] = 1;
				}
			}
		}

		//best[f][k] is the most pairs obtainable from fixture f and mesh k onwards.
		std::vector<int> best((F + 1) * (M + 1), 0);

		for (size_t f = F; f-- > 0; )
		{
			for (size_t k = M; k-- > 0; )
			{
				const int skipFixture = best[(f + 1) * (M + 1) + k];
				const int skipMesh = best[f * (M + 1) + k + 1];
				const int pair = fits[f * M + k]
					? 1 + best[(f + 1) * (M + 1) + k + 1] : 0;

				int take = skipFixture > skipMesh ? skipFixture : skipMesh;

				if (pair > take)
				{
					take = pair;
				}

				best[f * (M + 1) + k] = take;
			}
		}

		size_t f = 0, k = 0;

		while (f < F && k < M)
		{
			if (fits[f * M + k]
				&& best[f * (M + 1) + k] == 1 + best[(f + 1) * (M + 1) + k + 1])
			{
				m_FixtureAlignment[(int)f + 1] = placeIndex[k];
				f++;
				k++;
			}
			else if (best[(f + 1) * (M + 1) + k] >= best[f * (M + 1) + k + 1])
			{
				f++;
			}
			else
			{
				k++;
			}
		}

		//A SECOND, LOOSER PASS FOR WHAT THE FIRST LEFT UNMATCHED - and only for that.
		//
		//The centimetre tolerance above leaves fixtures whose mesh sits a little off the listed
		//position: on the Z-Performance a mirrored DEFORMATION at negative scale - the 3D carbon
		//fin at the front corner, list entry 198 - has its mesh 2.1 cm out sideways, so it never
		//paired, and nothing that works through the alignment could reach it (its 2D/3D flag
		//among them). Widening the first pass to 3 cm finds it but moves one pair that was right.
		//
		//So the first pass is kept exactly as it is, and each entry it left unmatched takes the
		//NEAREST UNCLAIMED mesh OF ITS OWN TYPE within 3 cm. Nothing already matched can change.
		//Checked offline on that car's own two lists: +17 matches (414 -> 431), entry 198 -> mesh
		//281, and none of the 414 moved.
		m_AlignmentSecondPass = 0;

		std::set<int> claimed;

		for (std::map<int, int>::const_iterator it = m_FixtureAlignment.begin();
			it != m_FixtureAlignment.end(); ++it)
		{
			claimed.insert(it->second);
		}

		const float LOOSE = 3.0f;

		for (size_t fi = 0; fi < F; fi++)
		{
			if (m_FixtureAlignment.count((int)fi + 1))
			{
				continue;
			}

			int bestMesh = -1;
			float bestDistance = LOOSE;

			for (size_t ki = 0; ki < M; ki++)
			{
				const int mesh = placeIndex[ki];

				if (claimed.count(mesh))
				{
					continue;
				}

				const std::map<int, std::string>::const_iterator kind = m_FixtureKinds.find(mesh);

				if (kind == m_FixtureKinds.end() || kind->second != list[fi].kind)
				{
					continue;
				}

				const float dx = fabsf(place[ki]->x - list[fi].x);
				const float dy = fabsf(place[ki]->z - listL[fi]);
				const float dz = fabsf(place[ki]->y - listV[fi]);
				const float d = dx > dy ? (dx > dz ? dx : dz) : (dy > dz ? dy : dz);

				if (d < bestDistance)
				{
					bestDistance = d;
					bestMesh = mesh;
				}
			}

			if (bestMesh >= 0)
			{
				m_FixtureAlignment[(int)fi + 1] = bestMesh;
				claimed.insert(bestMesh);
				m_AlignmentSecondPass++;
			}
		}

		if (!m_FixtureAlignment.empty())
		{
			m_AlignmentByPosition = true;
			return;
		}
	}

	//NOTHING TO MATCH ON, so fall back to the type sequence exactly as before.
	//
	//SEEK AND RESYNC, one fixture at a time. For each fixture, walk forward to the next mesh of
	//the SAME TYPE and take it, then step on by one. Seeking is self-correcting in a way that
	//counting never was: every fixture re-finds its own type, so a miscount costs ONE fixture
	//instead of throwing the rest of the list out of step.
	size_t mirrored = 0;

	for (size_t f = 0; f < list.size(); f++)
	{
		if (list[f].mirrored)
		{
			mirrored++;
		}
	}

	m_AlignmentExact = (list.size() + mirrored) == meshType.size();
	m_AlignmentMirrored = (int)mirrored;

	if (m_AlignmentExact)
	{
		size_t dry = 0;

		for (size_t f = 0; f < list.size(); f++)
		{
			if (dry >= meshType.size() || meshType[dry] != list[f].kind)
			{
				m_AlignmentExact = false;
				break;
			}

			dry += list[f].mirrored ? 2 : 1;
		}
	}

	size_t at = 0;

	for (size_t f = 0; f < list.size(); f++)
	{
		size_t seek = at;

		while (seek < meshType.size() && meshType[seek] != list[f].kind)
		{
			seek++;
		}

		if (seek >= meshType.size())
		{
			continue;
		}

		m_FixtureAlignment[(int)f + 1] = meshIndex[seek];
		at = seek + 1;

		if (m_AlignmentExact && list[f].mirrored)
		{
			at++;
		}
	}
}

void AuExpManager::MergeParts()
{
	//COUNTED BEFORE ANYTHING IS POOLED, because after this runs the fixtures are gone into
	//meshes named after materials and the question cannot be asked any more.
	//
	//The question: a prop marker names a fixture by its POSITION in TrimInfo.Fixtures, and the
	//meshes here are named `FX_EFixtureType__EFT_<type>_<n>_<sub>` where <n> is something else
	//entirely - it reaches 526 on a car with 351 fixtures, so it is neither a global index nor
	//a per-type one. If the DLL is handed one part per fixture, the ORDER is the mapping.
	std::set<int> fixtureIndices;
	

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		const std::string& name = m_Model.parts[i].name;

		if (name.compare(0, 18, "FX_EFixtureType__E") != 0)
		{
			continue;
		}

		m_FixturePartsSeen++;

		const int value = FixtureMeshIndex(name);

		if (value < 0)
		{
			continue;
		}

		if (m_FixtureIndexLow < 0 || value < m_FixtureIndexLow) m_FixtureIndexLow = value;
		if (value > m_FixtureIndexHigh) m_FixtureIndexHigh = value;

		//THE NUMBER THAT DECIDES THE MAPPING. 603 parts arrived on a car with 351 fixtures,
		//because one fixture can hand over several (a face and its _BACK). If the DISTINCT
		//indices number 351, then each index is one fixture and sorting them gives the list
		//order - which is all a `~prop:` marker needs, since it names a list POSITION.
		fixtureIndices.insert(value);

		//THE TYPE THAT ARRIVED AT THIS INDEX. Printed in the report so the mesh side and the
		//script's fixture list can be laid against each other - the types are landmarks, and a
		//run of one kind on one side has to line up with the same run on the other. Three
		//guesses at the instance rule have now been made without this, and each looked right
		//until a car with a different mix of fixtures came along.
		if (m_FixtureKinds.find(value) == m_FixtureKinds.end())
		{
			//SCANNED BY TOKEN, exactly as FixtureMeshIndex does a few lines up, and for the
			//reason its own comment already gives: "3D" IS A TYPE AND NOT A NUMBER.
			//
			//This used find_first_of("0123456789") on characters. On `3D_420_0` that lands on
			//the '3' at position 0, and the guard against substr(0, -1) then skipped the trim
			//altogether - so the kind stayed "3D_420_0" and could never match the script's
			//plain "3D". It costs nothing on a car of headlights and interiors and everything
			//on one built out of 3D fixtures: 565 of 571 meshes unmatchable, 6 positions
			//resolved out of 351, and so no prop and no steering wheel found at all.
			const size_t eft = name.find("EFT_");
			std::string kind = name.substr(eft + 4);
			size_t cut = std::string::npos;

			for (size_t at = 0; at < kind.size(); )
			{
				const size_t end = kind.find('_', at);
				const size_t stop = (end == std::string::npos) ? kind.size() : end;
				const std::string token = kind.substr(at, stop - at);

				if (!token.empty()
					&& token.find_first_not_of("0123456789") == std::string::npos)
				{
					cut = at;
					break;
				}

				if (end == std::string::npos)
				{
					break;
				}

				at = end + 1;
			}

			if (cut != std::string::npos && cut > 0)
			{
				kind = kind.substr(0, cut - 1);
			}

			m_FixtureKinds[value] = kind;
		}
	}

	m_FixtureIndexDistinct = (int)fixtureIndices.size();

	//Now both lists are in hand, so a marker's list position can be turned into a mesh index.
	BuildFixtureAlignment();

	//Before anything merges, so a painted mirror of any fixture type can be kept apart below
	ResolveMirrorFixtures();

	//THE INFOTAINMENT SCREEN, HERE AND NOWHERE EARLIER. It turns the script's list positions into
	//meshes through the alignment just built, and it has to run before anything below merges the
	//fixture meshes and loses the EFT_ names that alignment rests on. It was first called just
	//before MergeParts - where the alignment did not exist yet - and on the first car painted
	//AC_INFO the report said the fixture "could not be matched to a mesh".
	SetupInfotainment();

	//Before the merge, while the EFT_ names still say which surfaces are 3D or interior
	SplitStampByFixtureType();

	if (m_Model.parts.size() < 2)
	{
		return;
	}

	//kn5 indices are SIXTEEN BIT, so a mesh holds 65,536 vertices and not one more. The cap
	//sits below that rather than at it, so that appending a large part to an almost-full
	//chunk cannot overrun - the check is made before the append, not after.
	const size_t VERTEX_CAP = 60000;

	m_MergedBefore = (int)m_Model.parts.size();

	//Counted afresh, so a second export in one session cannot inherit the first one's cabin
	m_InteriorMeshes = 0;

	//Counted HERE, while the names still say where a mesh came from. Merging is by material
	//and mixes sources, so after it there is no FX_ENGINE left to count - and a report line
	//that silently reads zero is worse than no line, which has caught this exporter before.
	{
		const char* extraKeys[3] = { "FX_ENGINE", "FX_EXHAUST", "FX_CHASSIS" };

		for (int e = 0; e < 3; e++)
		{
			m_ExtraChunks[e] = 0;
			m_ExtraVerts[e] = 0;

			for (size_t i = 0; i < m_Model.parts.size(); i++)
			{
				if (m_Model.parts[i].name.compare(0, strlen(extraKeys[e]), extraKeys[e]) == 0)
				{
					m_ExtraChunks[e]++;
					m_ExtraVerts[e] += (unsigned int)m_Model.parts[i].vertices.size();
				}
			}
		}
	}

	//Which group each part joins, or -1 for a part that keeps its own mesh
	std::vector<int> groupOf(m_Model.parts.size(), -1);
	std::vector<int> groupMaterial;
	std::vector<bool> groupInterior;
	std::map<std::string, int> seen;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		const AuExpKn5::Material& m = m_Model.materials[m_Model.parts[i].material];

		//A LAMP KEEPS ITS OWN MESH. lights.ini and CSP's ext_config.ini name meshes one at a
		//time and make them glow, so a lamp merged into anything else lights all of it.
		//
		//ASKED OF THE SDK, THE SAME WAY lights.ini DECIDES. This used to test the material
		//NAME for "Headlight", "Brakelight", "Reversinglight" or "Indicatorlight" - a second,
		//weaker answer to a question BuildLightsIni already answers properly by reading
		//AuCarExpLightType off the material. The two disagreed on exactly the lamps whose
		//materials are named generically, `FixtureReflector_*` and `FixtureBulb_Light_*`,
		//which are most of them: those merged by material, so every reflector on the car
		//pooled into ONE mesh - and lights.ini then named that mesh.
		//
		//Measured on the 180T: the mesh written as LIGHT_2 spans **3.89 m of car**, front
		//reflectors and rear in one lump, so switching the headlights on lit the whole car.
		//That is the reported "lights are too bright" - not the COLOR values, which are
		//already below the fleet's own (our brakes 200 against a median of 250).
		//
		//Two implementations of one question is the bug; asking the authority once is the
		//fix. Same shape as the two-sided count that shipped a malformed kn5.
		const bool lamp = m.lightType >= 0;

		//So does glass. AC sorts transparent surfaces per NODE, so merging windows that are
		//metres apart into one node is asking for them to be drawn in the wrong order
		//against each other. There is little to gain either way - the glass on this car is
		//a few hundred triangles.

		//AND SO DOES A MIRROR, for the same reason as a lamp: mirrors.ini names ONE mesh to
		//paint a live reflection onto, and a mirror merged into the bodywork would reflect
		//the world across whatever else shared its material. This is why the mirrors were
		//dead twice over - no mirrors.ini, and nothing left to put in it.
		const bool mirror = m_Model.parts[i].name.find("EFT_MIRROR") != std::string::npos
			|| m_MirrorFixtures.count(FixtureMeshIndex(m_Model.parts[i].name)) != 0;

		//AND SO DOES THE STEERING WHEEL, for the same reason again: AC turns a node called
		//STEER_HR from steering input, and a wheel merged into the bodywork would spin the
		//whole car with it.
		//
		//Which part that is comes from the Lua over the geometry channel, because only the Lua
		//can read the `~prop:` marker in the car's description and only this side knows mesh
		//names. The number it sends is an INSTANCE index: a mirrored fixture is ONE entry in
		//Automation's fixture list and TWO meshes, so the marker's list position has to be
		//walked into an instance count before it means anything here.
		//A MARKER GIVES A LIST POSITION; the alignment turns it into the mesh index.
		const std::map<int, int>::const_iterator steerAt =
			m_FixtureAlignment.find(m_SteerMeshIndex);
		const int steerMesh = (steerAt == m_FixtureAlignment.end()) ? -1 : steerAt->second;

		const bool steering = (steerMesh >= 0)
			&& (FixtureMeshIndex(m_Model.parts[i].name) == steerMesh);

		//AND EVERY OTHER NAMED PROP, for the same reason - a needle merged into the dashboard
		//sweeps the dashboard. The name AC is told to turn is applied here.
		bool namedProp = false;

		{
			const int index = FixtureMeshIndex(m_Model.parts[i].name);

			for (int p = 0; p < AuExpKn5::PropSlotCount && !namedProp; p++)
			{
				const std::map<int, int>::const_iterator propAt =
					m_FixtureAlignment.find(m_PropMesh[p]);
				int propMesh =
					(propAt == m_FixtureAlignment.end()) ? -1 : propAt->second;

				if (propMesh >= 0 && m_PropMirror[p])
				{
					propMesh = MirrorOfMesh(propMesh);
				}

				if (propMesh >= 0 && index == propMesh)
				{
					m_PropFound[p] = m_Model.parts[i].name;

					//WHERE THAT MESH ACTUALLY SITS, which is where its node belongs.
					{
						const std::map<int, MeshPlace>::const_iterator at =
							m_MeshPlaces.find(propMesh);

						if (at != m_MeshPlaces.end())
						{
							m_Geometry.propMeshX[p] = at->second.x * 0.01f;
							m_Geometry.propMeshY[p] = at->second.y * 0.01f;
							m_Geometry.propMeshZ[p] = at->second.z * 0.01f;
							m_Geometry.propPivotKnown[p] = true;
							m_Geometry.pivotIsMeshPlacement = true;
							m_Geometry.datumGap = m_AlignmentResidual * 0.01f;
						}
					}
					m_Model.parts[i].name = AuExpKn5::PropSlots[p].object;
					namedProp = true;
				}
			}
		}

		if (steering)
		{
			m_SteerMeshFound = m_Model.parts[i].name;

			{
				const std::map<int, MeshPlace>::const_iterator at =
					m_MeshPlaces.find(steerMesh);

				if (at != m_MeshPlaces.end())
				{
					m_Geometry.steerMeshX = at->second.x * 0.01f;
					m_Geometry.steerMeshY = at->second.y * 0.01f;
					m_Geometry.steerMeshZ = at->second.z * 0.01f;
					m_Geometry.steerPivotKnown = true;
					m_Geometry.pivotIsMeshPlacement = true;
					m_Geometry.datumGap = m_AlignmentResidual * 0.01f;
				}
			}

			//THE NAME AC ACTUALLY LOOKS FOR. Renamed rather than wrapped in a parent, because
			//every stock car with a turning wheel names the mesh itself - STEER_HR_SUB5 and
			//STEER_HR_SUB6 appear throughout the fleet's own configs.
			m_Model.parts[i].name = "STEER_HR";
		}

		if (lamp || mirror || steering || namedProp || m.transparent)
		{
			continue;
		}

		//Interior and exterior can share a material and must still not share a mesh: this
		//word is what decides which side of COCKPIT_HR a mesh is emitted on
		const bool interior = m_Model.parts[i].name.find("INTERIOR") != std::string::npos;

		if (interior)
		{
			m_InteriorMeshes++;
		}

		char key[64];
		sprintf_s(key, "%d|%d", m_Model.parts[i].material, interior ? 1 : 0);

		std::map<std::string, int>::const_iterator hit = seen.find(key);

		if (hit != seen.end())
		{
			groupOf[i] = hit->second;
			continue;
		}

		groupOf[i] = (int)groupMaterial.size();
		seen[key] = groupOf[i];
		groupMaterial.push_back(m_Model.parts[i].material);
		groupInterior.push_back(interior);
	}

	//What to call each merged mesh. A group whose parts all had ONE name between them keeps
	//it - which is how the generated floor pan stays BODY_FLOOR, the name the LOD config
	//lists it under.
	std::vector<std::string> groupName(groupMaterial.size());
	std::vector<bool> groupMixed(groupMaterial.size(), false);
	std::vector<bool> groupSeen(groupMaterial.size(), false);

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		const int g = groupOf[i];

		if (g < 0)
		{
			continue;
		}

		if (!groupSeen[g])
		{
			groupSeen[g] = true;
			groupName[g] = m_Model.parts[i].name;
		}
		else if (groupName[g] != m_Model.parts[i].name)
		{
			groupMixed[g] = true;
		}
	}

	//THE MATERIAL INDEX GOES IN THE NAME, because material NAMES are not unique.
	//
	//Automation ships several distinct materials called the same thing - six of this car's
	//are MP_Plastic_Inst and four are M_Carpaint - so naming a group after its material
	//alone collided, and Content Manager logged 113 "Duplicate name" lines and renamed them
	//to MESH_M_Carpaint___$unique:0 and so on. It copes, but a colliding name cannot be used
	//to point at one mesh, which is exactly what the LOD lists are for.
	//
	//The index is the group's own material, so it is unique by construction, and it doubles
	//as a way back to the material table when reading a report.
	std::set<std::string> taken;

	for (size_t g = 0; g < groupMaterial.size(); g++)
	{
		if (!groupMixed[g])
		{
			//A group that had one name between them keeps it - that is how the floor pan
			//stays BODY_FLOOR - but two such groups can still land on the same name
			if (taken.insert(groupName[g]).second)
			{
				continue;
			}
		}

		std::string mat = m_Model.materials[groupMaterial[g]].name;

		//An EXTERIOR mesh must not end up with that word in its name, or it would be
		//emitted under COCKPIT_HR and vanish six metres from the camera
		for (size_t q = mat.find("INTERIOR"); q != std::string::npos; q = mat.find("INTERIOR", q))
		{
			mat.replace(q, 8, "INT");
		}

		char index[16];
		sprintf_s(index, "_%d", groupMaterial[g]);

		groupName[g] = (groupInterior[g] ? "INTERIOR_MESH_" : "MESH_") + mat + index;
		taken.insert(groupName[g]);
	}

	//Build them. Parts are moved rather than copied - this runs over the whole car, and the
	//vertex buffers are the largest thing the exporter holds.
	std::vector<AuExpKn5::MeshPart> out;
	out.reserve(m_Model.parts.size());

	std::vector<int> openChunk(groupMaterial.size(), -1);
	std::vector<int> chunkNo(groupMaterial.size(), 0);

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		AuExpKn5::MeshPart& part = m_Model.parts[i];
		const int g = groupOf[i];

		if (g >= 0 && openChunk[g] >= 0
			&& out[openChunk[g]].vertices.size() + part.vertices.size() <= VERTEX_CAP)
		{
			AuExpKn5::MeshPart& dst = out[(size_t)openChunk[g]];

			const unsigned int base = (unsigned int)dst.vertices.size();

			dst.vertices.insert(dst.vertices.end(), part.vertices.begin(), part.vertices.end());

			for (size_t q = 0; q < part.indices.size(); q++)
			{
				dst.indices.push_back((unsigned short)(base + part.indices[q]));
			}

			continue;
		}

		out.push_back(AuExpKn5::MeshPart());

		AuExpKn5::MeshPart& fresh = out.back();

		fresh.material = part.material;
		fresh.transparent = part.transparent;
		fresh.vertices.swap(part.vertices);
		fresh.indices.swap(part.indices);

		if (g < 0)
		{
			fresh.name = part.name;
			continue;
		}

		chunkNo[g]++;
		fresh.name = groupName[g];

		//Only where a group outgrew one mesh, so the common case reads as one name
		if (chunkNo[g] > 1)
		{
			char suffix[16];
			sprintf_s(suffix, "_%d", chunkNo[g]);
			fresh.name += suffix;
		}

		openChunk[g] = (int)out.size() - 1;
	}

	m_Model.parts.swap(out);
	m_MergedAfter = (int)m_Model.parts.size();
}


//HOW BIG THE PANEL IS, IN ITS OWN PLANE.
//
//A scriptable display stretches its canvas across the mesh's 0..1 UVs, so a canvas cut to
//the wrong shape squashes everything drawn on it. The panel is flat but not necessarily
//axis-aligned - a dash screen is usually raked back - so the two axes are recovered from
//the face's own normal rather than assumed to be X and Y:
//
//  across = up x normal      (horizontal, level, lying in the face)
//  down   = normal x across  (the other one, which picks the rake up for free)
//
//Projecting every vertex onto those two gives the panel's true width and height whatever
//angle it is hung at.
//A SCREEN MATERIAL WITHOUT ITS COPY NUMBER. `abscreen_race_57` and `abscreen_race` are one
//material to Automation and one dash to a driver; the number is what the exporter adds when a
//material is instanced. Case is folded with it, since nothing else here trusts Automation's.
std::string AuExpManager::ScreenMaterialBase(const std::string& name)
{
	std::string base = name;

	size_t end = base.size();

	while (end > 0 && base[end - 1] >= '0' && base[end - 1] <= '9')
	{
		end--;
	}

	if (end > 0 && end < base.size() && base[end - 1] == '_')
	{
		base.erase(end - 1);
	}

	for (size_t c = 0; c < base.size(); c++)
	{
		base[c] = (char)tolower((unsigned char)base[c]);
	}

	return base;
}


void AuExpManager::MeasureDashScreen(int part)
{
	m_ScreenW = 0;
	m_ScreenH = 0;

	if (part < 0)
	{
		return;
	}

	const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[part].vertices;

	float nx = 0.0f, ny = 0.0f, nz = 0.0f;

	for (size_t i = 0; i < v.size(); i++)
	{
		nx += v[i].nx;
		ny += v[i].ny;
		nz += v[i].nz;
	}

	float len = sqrtf(nx * nx + ny * ny + nz * nz);

	//A panel whose normals cancel out is not a flat screen, so fall back to facing forward
	if (len < 1e-4f)
	{
		nx = 0.0f; ny = 0.0f; nz = 1.0f; len = 1.0f;
	}

	nx /= len; ny /= len; nz /= len;

	//up x normal. If the panel lies flat - a console screen facing the roof - up and the
	//normal are parallel and the cross product vanishes, so take the car's X across instead
	float ax = nz, ay = 0.0f, az = -nx;
	float alen = sqrtf(ax * ax + az * az);

	if (alen < 1e-4f)
	{
		ax = 1.0f; ay = 0.0f; az = 0.0f; alen = 1.0f;
	}

	ax /= alen; ay /= alen; az /= alen;

	//normal x across
	const float dx = ny * az - nz * ay;
	const float dy = nz * ax - nx * az;
	const float dz = nx * ay - ny * ax;

	float loA = 1e9f, hiA = -1e9f, loD = 1e9f, hiD = -1e9f;

	for (size_t i = 0; i < v.size(); i++)
	{
		const float a = v[i].px * ax + v[i].py * ay + v[i].pz * az;
		const float d = v[i].px * dx + v[i].py * dy + v[i].pz * dz;

		if (a < loA) loA = a;
		if (a > hiA) hiA = a;
		if (d < loD) loD = d;
		if (d > hiD) hiD = d;
	}

	const float wide = hiA - loA;
	const float tall = hiD - loD;

	if (wide <= 0.0f || tall <= 0.0f)
	{
		return;
	}

	//THE ARTWORK'S SHAPE WHERE THERE IS ARTWORK.
	//
	//Automation's standard dash ships a 2048x1024 texture with the whole layout painted on it,
	//and its screen samples ALL of that texture - so the canvas replaces the artwork, and has
	//to be drawn in the artwork's own space to land where it did. Cut to the panel instead,
	//which is what this did first, the PS Auris got a 512x135 strip laid over a 2:1 picture,
	//and the dash - a copy of that picture - would have been squashed to a quarter its height.
	//
	//A screen that brought no real picture - some carry a blank 2x2 - has nothing to match,
	//and keeps the panel's own proportions below.
	const int material = m_Model.parts[part].material;
	const AuCarExpTexture* artwork = (material >= 0 && (size_t)material < m_Model.materials.size())
		? m_Model.materials[material].diffuseTexture : nullptr;

	//AND THE STANDARD DASH GETS ITS OWN SPACE EVEN WHEN AUTOMATION SENDS NO PICTURE. Several cars
	//carry `abscreen_race` with a blank 8x8 or 2x2 in place of the artwork, but the uvs still
	//frame the same 2:1 layout - the PS Lyft's split pieces sit on its gear and speed cells - so
	//the canvas is that layout's shape either way. Cut to the Lyft's panel it came out 1024x192,
	//and every cell was squashed three to one onto its piece.
	std::string lowerMaterial = material >= 0 && (size_t)material < m_Model.materials.size()
		? m_Model.materials[material].name : std::string();

	for (size_t c = 0; c < lowerMaterial.size(); c++)
	{
		lowerMaterial[c] = (char)tolower((unsigned char)lowerMaterial[c]);
	}

	if (lowerMaterial.find("abscreen") != std::string::npos)
	{
		m_ScreenW = 1024;
		m_ScreenH = 512;
		return;
	}

	if (artwork != nullptr && artwork->GetWidth() >= 256 && artwork->GetHeight() >= 128)
	{
		m_ScreenW = 1024;
		m_ScreenH = (int)(1024.0f * (float)artwork->GetHeight() / (float)artwork->GetWidth() + 0.5f);

		if (m_ScreenH < 128) m_ScreenH = 128;
		if (m_ScreenH > 1024) m_ScreenH = 1024;
		return;
	}

	//1024 across keeps the type crisp on a panel the size of a hand and is still cheap to
	//redraw every frame. The other side follows the panel's real proportions, clamped so a
	//sliver of a mesh cannot ask for a canvas the size of a wall
	m_ScreenW = 1024;
	m_ScreenH = (int)(1024.0f * tall / wide + 0.5f);

	if (m_ScreenH < 192) m_ScreenH = 192;
	if (m_ScreenH > 1024) m_ScreenH = 1024;
}


//extension/dash.lua - what the instrument panel actually shows.
//
//Vanilla AC cannot draw a digital dash. Its [DISPLAY_n] block only makes a mesh glow, which
//is why the panel came out as a lit black rectangle - the mesh was found and named
//correctly, there was simply nothing painting it. CSP's scriptable displays are the part
//that draws, and they are a Lua script plus a block in ext_config.ini naming the mesh.
//
//The script is generated rather than shipped whole because three things are baked into it:
//the canvas size - the ARTWORK's shape where the screen carries artwork, see
//MeasureDashScreen - whether the car is electric, and the screen mesh whose glow it sets.
//The layout is Automation's standard race dash as BeamNG shows it, measured off that same
//artwork and laid out in fractions of the canvas; the script itself is in WriteDashScreen.
//`python tools/dashpreview.py` runs it and shows what it draws.
//THE WARNING LAMPS ON AUTOMATION'S MODULAR DASH, WIRED TO THE CAR'S OWN STATE.
//
//Automation's dash fixtures carry one lamp per icon, each on its own material: Gauge_signal_L,
//Gauge_highbeam, Gauge_lowfuel and so on. In BeamNG they light up - that game reads the same
//names - and in AC they were painted icons that never changed, which is what was reported on
//2026-09-17 with a shot of the BeamNG set beside them.
//
//AC HAS NO SECTION FOR THIS. digital_instruments.ini's [LED_n] only switches on engine rpm, and
//that is the whole of vanilla's vocabulary for a warning lamp. CSP can do it, but not through a
//config either: its conditions vocabulary is undocumented here and could not be read out of the
//binary with any confidence. What IS certain is its Lua - `ac.findMeshes('material:...')` takes
//the same filters the config does, `setMaterialProperty` writes ksEmissive, and the car state
//carries every quantity these lamps want, each one checked in extension/internal/lua-sdk before
//it was used here. So the lamps are driven by a script of ours, the way the dash screen already is.
//
//THE GLOW IS THE ICON'S OWN COLOUR. Automation paints each lamp the colour it should light -
//green arrows, blue main beam, amber fuel - so multiplying that up is both simpler and more
//faithful than a table of colours invented here. Unlit is emissive zero: the icon stays as a
//dark shape on the panel, which is what an unlit telltale looks like.
void AuExpManager::WriteTellTales()
{
	//What each lamp watches. Matched on a fragment because Automation's names vary in case and
	//separator, and anything unmatched is left alone rather than wired to the wrong quantity.
	//
	//WHAT IT LOOKS LIKE IS THE WRITER'S HALF - see TellTaleSymbol, which matches the same
	//fragments and answers with a symbol to draw. Automation ships no artwork for these at all.
	struct Lamp
	{
		const char* fragment;
		const char* condition;

		//What the icon means, for a car that did not paint its lamps - see below
		unsigned char r, g, b;
	};

	static const Lamp LAMPS[] =
	{
		{ "signal_l", "car.turningLeftLights", 40, 220, 60 },
		{ "signal_r", "car.turningRightLights", 40, 220, 60 },
		{ "hazard", "car.hazardLights", 235, 90, 20 },
		//Blue for main beam, green for dipped, which is ISO's own answer and the only thing
		//that tells the two apart at a glance.
		{ "highbeam", "car.highBeams", 40, 110, 255 },
		{ "lowbeam", "car.lowBeams or car.headlightsActive", 40, 220, 60 },
		{ "lowfuel", "car.fuel < LOW_FUEL", 235, 150, 20 },
		{ "pbrake", "car.handbrake > 0.1", 230, 40, 30 },
		{ "parking", "car.handbrake > 0.1", 230, 40, 30 },
		{ "esc", "car.tractionControlInAction or car.absInAction", 235, 150, 20 },
		{ "tcs", "car.tractionControlInAction", 235, 150, 20 },
		{ "traction", "car.tractionControlInAction", 235, 150, 20 },
		{ "abs", "car.absInAction", 235, 150, 20 },
		//A battery lamp and an oil lamp both mean "the engine is not turning", which is the
		//one reading AC can give honestly - it models neither an alternator nor oil pressure
		//at idle. Both go out as soon as it fires.
		{ "battery", "car.rpm < 100", 230, 40, 30 },
		{ "lowpressure", "car.rpm < 100", 230, 40, 30 },
		{ "oil", "car.rpm < 100", 230, 40, 30 },
		//Engine life is AC's own damage figure: 1000 is new, 0 is broken.
		{ "checkengine", "car.engineLifeLeft < 990", 235, 150, 20 }
	};

	m_TellTales.clear();
	m_TellTalesUnknown = 0;

	std::string entries;
	std::set<std::string> seen;

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		if (m_Model.parts[p].vertices.empty())
		{
			continue;
		}

		const AuExpKn5::Material& mat = m_Model.materials[m_Model.parts[p].material];

		if (mat.name.compare(0, 6, "Gauge_") != 0 || seen.count(mat.name) != 0)
		{
			continue;
		}

		seen.insert(mat.name);

		std::string lower = mat.name;

		for (size_t c = 0; c < lower.size(); c++)
		{
			lower[c] = (char)tolower((unsigned char)lower[c]);
		}

		const Lamp* lamp = nullptr;

		for (size_t k = 0; k < sizeof(LAMPS) / sizeof(LAMPS[0]) && !lamp; k++)
		{
			if (lower.find(LAMPS[k].fragment) != std::string::npos)
			{
				lamp = &LAMPS[k];
			}
		}

		if (lamp == nullptr)
		{
			m_TellTalesUnknown++;
			m_TellTales.push_back(mat.name + " - no state in AC answers to this one");
			continue;
		}

		//THE ICON'S OWN COLOUR WHERE IT HAS ONE, AND ITS MEANING'S WHERE IT DOES NOT.
		//
		//Some cars paint each lamp the colour it should light, and following that is more
		//faithful than any table here. Not every car does: the PS Auris' lamps arrive WHITE
		//with a 2x2 black texture - the icon is the mesh's own shape - so lighting them in
		//their "own" colour lit ten white blobs.
		//
		//White, or near-black, is the tell that the material carries no colour of its own, and
		//then the lamp takes the colour its meaning has had since ISO 2575: green for the
		//indicators and low beam, blue for main beam, red for the brake, battery and oil, amber
		//for the warnings that are not faults.
		const int high = mat.r > mat.g ? (mat.r > mat.b ? mat.r : mat.b)
			: (mat.g > mat.b ? mat.g : mat.b);
		const int low = mat.r < mat.g ? (mat.r < mat.b ? mat.r : mat.b)
			: (mat.g < mat.b ? mat.g : mat.b);

		const bool colourless = high - low < 24;

		const unsigned char cr = colourless ? lamp->r : mat.r;
		const unsigned char cg = colourless ? lamp->g : mat.g;
		const unsigned char cb = colourless ? lamp->b : mat.b;

		//Lifted into the emissive range: stock cars run their lit lamps around 2, and a colour
		//arrives here as 0-255. The symbol itself is white in the sheet the writer draws, so
		//this is the whole of what makes a lamp green or red.
		const float lift = 2.2f / 255.0f;

		entries += Format(
			"  { '%s', function(car) return %s end, rgb(%.3f, %.3f, %.3f) },\r\n",
			mat.name.c_str(), lamp->condition, cr * lift, cg * lift, cb * lift);

		m_TellTales.push_back(mat.name + " -> " + lamp->condition
			+ (colourless ? " (its own colour is blank, so the icon's meaning picks one)" : ""));
	}

	if (entries.empty())
	{
		return;
	}

	//The tank is the exporter page's, in AC's litres - see the fuel note in the script. Eight
	//per cent or three litres, whichever is more, which is where car.ini's own light sits.
	float lowFuel = m_FuelTankLitres * m_FuelVolumeScale * 0.08f;

	if (lowFuel < 3.0f)
	{
		lowFuel = 3.0f;
	}

	std::string lua =
		"--Warning lamps, lit from the car's own state.\r\n"
		"--Written by the Assetto Corsa exporter.\r\n"
		"--\r\n"
		"--The SYMBOLS are not here: Automation ships a dash lamp a 2x2 black texture and no\r\n"
		"--other map at all, so the exporter draws them itself into telltales.dds, one sheet laid\r\n"
		"--out by the lamps' own uvs. The material is alpha tested against it, which is why a\r\n"
		"--lamp is a symbol on the panel rather than a box. All that is left for a script is\r\n"
		"--which of them is lit, and in what colour.\r\n"
		"\r\n";

	lua += Format("local LOW_FUEL = %.1f\r\n\r\n", lowFuel);

	//HOW BRIGHT A LIT LAMP IS, as a multiple of the colours below. Reported 2026-10-24 as "not
	//particularly bright" at 1: the colours peak at 2.2, the bottom of what the installed cars'
	//own cluster lamps use - textured LCD icons 2 to 7, LED lamps 30 to 60. 4 puts ours in the
	//middle of the textured ones. A line at the top of the car's own file, so it is tuned per car
	//without exporting again.
	lua +=
		"--HOW BRIGHT A LIT LAMP IS. 1 is the colour below as it stands; raise it if they read dim\r\n"
		"--in daylight, lower it if they bloom at night.\r\n"
		"local BRIGHTNESS = 4.0\r\n\r\n";

	lua += "--material, what lights it, and the colour its meaning has had since ISO 2575\r\n";
	lua += "local LAMPS = {\r\n";
	lua += entries;
	lua += "}\r\n\r\n";

	lua +=
		"--Not black: an unlit telltale is a dark shape on the panel, not an empty one, and this\r\n"
		"--is what the material carries on its own before anything runs.\r\n"
		"local OFF = rgb(0.06, 0.06, 0.065)\r\n"
		"\r\n"
		"--Collected once. A material that is not in the model gives an empty reference, which\r\n"
		"--is dropped here rather than asked about every frame.\r\n"
		"local wired = {}\r\n"
		"\r\n"
		"for i = 1, #LAMPS do\r\n"
		"  local meshes = ac.findMeshes('material:' .. LAMPS[i][1])\r\n"
		"\r\n"
		"  if meshes ~= nil and #meshes > 0 then\r\n"
		"    local c = LAMPS[i][3]\r\n"
		"\r\n"
		"    wired[#wired + 1] = { meshes = meshes, test = LAMPS[i][2],\r\n"
		"      colour = rgb(c.r * BRIGHTNESS, c.g * BRIGHTNESS, c.b * BRIGHTNESS) }\r\n"
		"  end\r\n"
		"end\r\n"
		"\r\n"
		"--WRITTEN ONLY WHEN IT CHANGES. setMaterialProperty is a scene edit, and a blinker is\r\n"
		"--the only one of these that moves often; the rest would be the same write sixty times\r\n"
		"--a second.\r\n"
		"--\r\n"
		"--`car` IS CSP'S OWN GLOBAL, not a lookup of our own. A script that asked for car 0\r\n"
		"--would light this car's lamps from someone else's in a replay or online.\r\n"
		"function script.update(dt)\r\n"
		"  if car == nil then\r\n"
		"    return\r\n"
		"  end\r\n"
		"\r\n"
		"  for i = 1, #wired do\r\n"
		"    local lamp = wired[i]\r\n"
		"    local ok, lit = pcall(lamp.test, car)\r\n"
		"\r\n"
		"    lit = ok and lit and true or false\r\n"
		"\r\n"
		"    if lit ~= lamp.lit then\r\n"
		"      lamp.lit = lit\r\n"
		"      lamp.meshes:setMaterialProperty('ksEmissive', lit and lamp.colour or OFF)\r\n"
		"    end\r\n"
		"  end\r\n"
		"end\r\n";

	WriteExportFile(L"extension/telltales.lua", lua.c_str(), (int)lua.size());
}


//WHICH WAY ROUND A PULLED LEVER TURNS THE PART. The spinners next door found that AC turns a
//node against the marker's own sense, and this follows them; if a door is reported opening the
//wrong way, this is the line to flip and nothing else.
static const float HANDBRAKE_TURN_SIGN = -1.0f;


//THE CAMERAS AC CYCLES WITH F6, which 123 of the 125 library cars carry and ours carried none
//of at all. Reported as broken external cameras on a 12 m bus, and the diagnosis is worth
//writing down because only half of it is fixable here:
//
//  THE CHASE CAMERA IS NOT A CAR SETTING. system/cfg/chase_cam.ini places both of AC's chase
//  views globally - 3.0 m behind the origin at 1.4 m up, and 3.9 m at 1.9 - and no car in the
//  library carries a key that moves them. On a 12 m vehicle whose origin is the middle of its
//  wheelbase, 3 m behind sits inside the passenger compartment, and nothing shipped with the
//  car can change that.
//
//  THESE CAN BE. Each entry is a camera mounted ON the car, so it is ours to place, and F6
//  cycles them. That is how a long vehicle gets a usable outside view.
//
//EVERY POSITION IS DERIVED FROM THE CAR, never a constant: the body's own bounds give the roof,
//the floor, the nose, the tail and the width, so the same rule frames a hatchback and a bus.
//The two numbers that are not measured are AC's own conventions, taken at the library's median
//over 771 cameras: FOV 60 (which 80% of them use exactly) and EXPOSURE 33.
void AuExpManager::WriteCameras()
{
	if (!m_ModelMeasured || !m_Geometry.groundKnown)
	{
		return;
	}

	//The body in AC's space: Y up from the road, Z along the car with the axle midpoint at the
	//origin. The same two corrections every other consumer of body space applies.
	const float roof = m_ModelMaxY - m_Geometry.groundY;
	const float floorY = m_ModelMinY - m_Geometry.groundY;
	const float nose = m_ModelMaxZ + m_Geometry.bodyShiftZ;
	const float tail = m_ModelMinZ + m_Geometry.bodyShiftZ;
	const float halfWidth = (m_ModelMaxX > -m_ModelMinX) ? m_ModelMaxX : -m_ModelMinX;

	const float length = nose - tail;
	const float height = roof - floorY;

	if (length < 1.0f || height < 0.5f || halfWidth < 0.3f)
	{
		return;
	}

	//What the outside views look AT: the middle of the car, a little above its waist, which is
	//what keeps a tall vehicle in frame as well as a low one.
	const float aimY = floorY + height * 0.55f;
	const float aimZ = (nose + tail) * 0.5f;

	std::string ini =
		"; Generated by the Automation Assetto Corsa exporter " ACEXPORTER_VERSION_STRING "\r\n"
		"; The cameras F6 cycles through. Every position is measured off this car's own body,\r\n"
		"; so they frame a bus and a hatchback alike.\r\n"
		";\r\n"
		"; AC's CHASE cameras are not here and cannot be: they are set once for every car in\r\n"
		"; system/cfg/chase_cam.ini, 3.0 m and 3.9 m behind the origin. On a long vehicle that\r\n"
		"; is inside the bodywork, which is what CHASE below is for.\r\n"
		"\r\n";

	int index = 0;

	//name, where it sits, and what it looks at
	struct View
	{
		const char* note;
		float px, py, pz;
		float tx, ty, tz;
	};

	const View views[] =
	{
		//OVER THE WINDSCREEN, looking ahead. On a bus this is the view from the top of the
		//cab; on a car it sits just above the roofline.
		{ "roof, looking ahead", 0.0f, roof + 0.08f, m_Geometry.driverEyeZ,
		  0.0f, aimY, nose + length },

		//ON THE FRONT WING, the shot every car in the library carries in some form. Held
		//inside the bodywork sideways and just behind the nose.
		{ "front wing", halfWidth - 0.15f, floorY + height * 0.45f, nose - 0.45f,
		  halfWidth - 0.15f, floorY + height * 0.45f, nose + length },

		//LOW AT THE NOSE. Derived from the floor rather than a fixed height, which is what the
		//bumper camera in car.ini cannot do.
		{ "low at the nose", 0.0f, floorY + 0.25f, nose - 0.10f,
		  0.0f, floorY + 0.25f, nose + length },

		//BEHIND AND ABOVE, looking at the car - the one that replaces the chase view AC places
		//inside a long body. Set back by three fifths of the car's own length, so it clears a
		//bus as readily as a coupe.
		{ "behind and above, the chase view", 0.0f, roof + height * 0.35f,
		  tail - length * 0.60f, 0.0f, aimY, aimZ },

		//AND FROM THE SIDE, far enough out to hold the whole car.
		{ "from the side", halfWidth + 2.0f + length * 0.25f, floorY + height * 0.70f,
		  aimZ + length * 0.20f, 0.0f, aimY, aimZ },
	};

	for (int v = 0; v < (int)(sizeof(views) / sizeof(views[0])); v++)
	{
		const View& view = views[v];

		float look[3] = { view.tx - view.px, view.ty - view.py, view.tz - view.pz };
		const float len = sqrtf(look[0] * look[0] + look[1] * look[1] + look[2] * look[2]);

		if (len < 0.01f)
		{
			continue;
		}

		for (int k = 0; k < 3; k++)
		{
			look[k] /= len;
		}

		//UP, SQUARED AGAINST THE LOOK. World up projected off the view direction and
		//normalised - a camera whose two vectors are not perpendicular rolls.
		float up[3] = { -look[0] * look[1], 1.0f - look[1] * look[1], -look[2] * look[1] };
		const float ul = sqrtf(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);

		if (ul < 0.01f)
		{
			continue;
		}

		for (int k = 0; k < 3; k++)
		{
			up[k] /= ul;
		}

		ini += Format("[CAMERA_%d]\r\n; %s\r\n", index, view.note);
		ini += Format("POSITION=%.4f,%.4f,%.4f\r\n", view.px, view.py, view.pz);
		ini += Format("FORWARD=%.5f,%.5f,%.5f\r\n", look[0], look[1], look[2]);
		ini += Format("UP=%.5f,%.5f,%.5f\r\n", up[0], up[1], up[2]);
		ini += "FOV=60\r\nEXPOSURE=33\r\nEXTERNAL_SOUND=1\r\n\r\n";
		index++;
	}

	m_CameraCount = index;

	if (index > 0)
	{
		WriteExportFile(L"data/cameras.ini", ini.c_str(), (int)ini.size());
	}
}


void AuExpManager::WriteHandbrakeParts()
{
	//WHAT THE PARKING BRAKE MOVES, turned by a script because AC has no channel for it.
	//
	//BeamNG reads `parkingbrake` off a `~prop:` marker and moves the part with the lever. The
	//bus this was reported against carries six of them, which are its three pairs of DOORS -
	//pull the lever and the doors open, which is what a bus does. Vanilla AC can turn a named
	//node from rpm, speed, fuel, water, oil and boost, and from nothing else, so the part was
	//simply ignored and the marker did nothing at all.
	//
	//CSP CAN, and the pieces were already here: the writer lifts each marked fixture into a
	//node of its own whose LOCAL Z is the axis it turns about, and a car script can set a
	//node's orientation. So the script holds each node's resting look and up, and turns the
	//up vector about the look vector - which is the axis - by the lever's travel.
	//
	//ORIENTATION RATHER THAN ROTATION, deliberately. `:rotate()` is relative and would
	//accumulate every frame; `:setRotation()` replaces the node's whole basis, and that basis
	//is what the geometry under it was rebased into. Setting look and up together leaves the
	//frame alone and states the angle absolutely, so a dropped frame cannot creep.
	std::string parts;
	int wired = 0;

	for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
	{
		if (strncmp(AuExpKn5::PropSlots[p].key, "PROP_PBRAKE", 11) != 0)
		{
			continue;
		}

		if (m_PropFound[p].empty() || m_Geometry.propHandbrakeTurn[p] == 0.0f)
		{
			continue;
		}

		//AND THE POINT IT TURNS ABOUT, as an offset from the node: HALF THE PANEL'S WIDTH
		//INSIDE THE CAR, level with the panel's middle.
		//
		//Shown 2026-10-22 against BeamNG: there the bus's leaves end square to the bus, each at
		//the edge of its own frame, running from the skin inward. Ours turned about their middle
		//and slid the marker's 0.2 m along the bus, which left every leaf 0.23 m short of its
		//frame, half outside the body - 1.18 m clear of a 1.75 m doorway. Turned the same way
		//(which the user confirmed is right) about a point half a leaf inside, a leaf lands
		//exactly as BeamNG has it, sweeping in and across as it goes; the measured width and
		//normal say where that point is, so it owes nothing to the marker. The marker's slide is
		//still read and reported, but nothing here moves by it.
		//
		//Zero on a part whose panel could not be measured: without the width and the normal
		//there is no such point, and the part turns about its own origin as it always did.
		const float half = m_Geometry.propPanel[p][1] * 0.5f;
		const float* out = m_Geometry.propPanelNormal[p];

		parts += Format("  { '%s', %.4f, %.4f, %.4f, %.4f },\r\n", AuExpKn5::PropSlots[p].object,
			m_Geometry.propHandbrakeTurn[p] * HANDBRAKE_TURN_SIGN,
			-half * out[0], -half * out[1], -half * out[2]);
		wired++;
	}

	m_HandbrakeParts = wired;

	if (wired == 0)
	{
		return;
	}

	std::string lua =
		"--What the parking brake moves on this car, written by the Automation\r\n"
		"--Assetto Corsa exporter. Re-exporting overwrites it.\r\n"
		"--\r\n"
		"--Each entry is a node the exporter lifted out of the body for a `parkingbrake`\r\n"
		"--marker: how far that part turns in degrees at a fully pulled lever, then WHERE IT\r\n"
		"--TURNS ABOUT, as an offset in metres from the node. The turn is about the node's own\r\n"
		"--Z, the axis measured off the panel; the offset moves that axis half the panel's width\r\n"
		"--into the car, so a door leaf ends square to the body at the edge of its frame.\r\n"
		"\r\n"
		"--How long a part takes to travel its whole sweep, in seconds. A LEVER's time, not a\r\n"
		"--door's: what is driving this is a handbrake, and a handbrake is pulled in a moment.\r\n"
		"local TRAVEL_SECONDS = 0.25\r\n"
		"\r\n"
		"local PARTS = {\r\n";

	lua += parts;

	lua +=
		"}\r\n"
		"\r\n"
		"--Collected once. A node that is not in the model gives an empty reference, which is\r\n"
		"--dropped here rather than asked about every frame.\r\n"
		"local wired = {}\r\n"
		"\r\n"
		"for i = 1, #PARTS do \r\n"
		"  local node = ac.findNodes(PARTS[i][1])\r\n"
		"\r\n"
		"  if node ~= nil and #node > 0 then \r\n"
		"    wired[#wired + 1] = {\r\n"
		"      node = node,\r\n"
		"      look = node:getLook(),\r\n"
		"      up = node:getUp(),\r\n"
		"      --WHERE IT RESTS, so the move below is relative to the model's own position\r\n"
		"      --rather than a place. Read once: nothing else moves this node.\r\n"
		"      home = node:getPosition(),\r\n"
		"      turn = math.rad(PARTS[i][2]),\r\n"
		"      offset = vec3(PARTS[i][3], PARTS[i][4], PARTS[i][5]),\r\n"
		"      offsets = PARTS[i][3] ~= 0 or PARTS[i][4] ~= 0 or PARTS[i][5] ~= 0,\r\n"
		"      at = 0,\r\n"
		"    }\r\n"
		"  end \r\n"
		"end \r\n"
		"\r\n"
		"--Rodrigues, written out rather than leaning on vec3's operators: the axis is a unit\r\n"
		"--vector, so the middle term is a plain cross product.\r\n"
		"local function turned(up, axis, angle)\r\n"
		"  local c, s = math.cos(angle), math.sin(angle)\r\n"
		"  local d = axis.x * up.x + axis.y * up.y + axis.z * up.z\r\n"
		"\r\n"
		"  return vec3(\r\n"
		"    up.x * c + (axis.y * up.z - axis.z * up.y) * s + axis.x * d * (1 - c),\r\n"
		"    up.y * c + (axis.z * up.x - axis.x * up.z) * s + axis.y * d * (1 - c),\r\n"
		"    up.z * c + (axis.x * up.y - axis.y * up.x) * s + axis.z * d * (1 - c))\r\n"
		"end \r\n"
		"\r\n"
		"--`car` IS CSP'S OWN GLOBAL, not a lookup of our own - a script that asked for car 0\r\n"
		"--would open this car's doors from someone else's lever in a replay or online.\r\n"
		"function script.update(dt)\r\n"
		"  if car == nil then \r\n"
		"    return \r\n"
		"  end \r\n"
		"\r\n"
		"  local pulled = car.handbrake\r\n"
		"\r\n"
		"  if pulled == nil then \r\n"
		"    return \r\n"
		"  end \r\n"
		"\r\n"
		"  --A DOOR TAKES TIME. The lever is a button on most wheels and a key on a keyboard,\r\n"
		"  --so `pulled` goes from 0 to 1 between two frames and the part jumped open with it -\r\n"
		"  --reported as doors that moved suddenly rather than swinging. The position travels\r\n"
		"  --towards the lever at a fixed rate instead, so a tap of the button still opens them\r\n"
		"  --fully and it takes the same time either way.\r\n"
		"  local step = dt / TRAVEL_SECONDS\r\n"
		"\r\n"
		"  for i = 1, #wired do \r\n"
		"    local part = wired[i]\r\n"
		"    local at = part.at\r\n"
		"\r\n"
		"    if at < pulled then \r\n"
		"      at = math.min(pulled, at + step)\r\n"
		"    elseif at > pulled then \r\n"
		"      at = math.max(pulled, at - step)\r\n"
		"    end \r\n"
		"\r\n"
		"    --Only when it has actually moved. These are scene edits, and a shut door is the\r\n"
		"    --state these parts spend nearly all of their time in.\r\n"
		"    if at ~= part.at then \r\n"
		"      part.at = at\r\n"
		"      part.node:setOrientation(part.look,\r\n"
		"        turned(part.up, part.look, part.turn * at))\r\n"
		"\r\n"
		"      --ABOUT A POINT HALF A LEAF INSIDE THE CAR, not its own middle: the node turns in\r\n"
		"      --place above, and moving it by the offset less the turned offset makes that a\r\n"
		"      --turn about the offset point, at every step of the sweep. A leaf swings in and\r\n"
		"      --across and ends square to the body at the edge of its frame, as in BeamNG.\r\n"
		"      if part.offsets then \r\n"
		"        local back = turned(part.offset, part.look, part.turn * at)\r\n"
		"\r\n"
		"        part.node:setPosition(vec3(\r\n"
		"          part.home.x + part.offset.x - back.x,\r\n"
		"          part.home.y + part.offset.y - back.y,\r\n"
		"          part.home.z + part.offset.z - back.z))\r\n"
		"      end \r\n"
		"    end \r\n"
		"  end \r\n"
		"end \r\n";

	WriteExportFile(L"extension/handbrake.lua", lua.c_str(), (int)lua.size());
}


void AuExpManager::WriteDashScreen()
{
	if (m_ScreenMesh.empty() || m_ScreenW <= 0 || m_ScreenH <= 0)
	{
		return;
	}

	std::string lua = R"LUA(--Digital dash, drawn onto the instrument panel Automation's interior fixture carries.
--Written by the Assetto Corsa exporter.
--
--THE LAYOUT IS AUTOMATION'S OWN - the standard race dash as BeamNG shows it, measured off the
--2048x1024 artwork the fixture ships: rev bar across the top, RPM beneath it, and a three by
--two grid - lap times and tyres, gear, readouts on top; boost, speed, bars below. Cars are
--designed around that screen, so a dash of our own devising was the wrong thing to give them.
--Nothing here is lifted from BeamNG's code; only the layout was copied, by measuring it.
--
--The canvas is the ARTWORK'S shape, not the panel's. The screen samples the whole of its
--texture, so the dash is drawn in the same space the artwork was painted in and stretches
--onto the panel exactly as that artwork does - in BeamNG as much as here.

local W, H = @W@, @H@
local ELECTRIC = @ELECTRIC@

--Type is sized off U, the height the canvas WOULD have at the artwork's 2:1. On that shape U
--is just H; on a squarer screen the type steps down instead of outgrowing its cells.
local U = math.min(H, W / 2)

--Colours read off the artwork, and all of them real colours - nothing above 1. The old dash
--drew its lit parts at 2 and more to make them glow, and a display target that clamps turns
--that amber into yellow and this lime into cream. The GLOW is the screen material's emissive
--instead, set once below, which is how Kunos light a display (their INT_Display carries 3).
local BLACK = rgbm(0, 0, 0, 1)
local GRID  = rgbm(0.32, 0.32, 0.34, 1)
local TRACK = rgbm(0.06, 0.06, 0.07, 1)
local DIM   = rgbm(0.20, 0.20, 0.22, 1)
local WHITE = rgbm(0.95, 0.95, 0.97, 1)
local LIME  = rgbm(0.78, 0.89, 0.22, 1)
local BLUE  = rgbm(0.25, 0.62, 0.92, 1)
local GREEN = rgbm(0.55, 0.84, 0.22, 1)
local RED   = rgbm(0.92, 0.24, 0.22, 1)
local AMBER = rgbm(0.98, 0.62, 0.10, 1)

--The screen glows on its own, day or night - at 2, which is what giulia's own display runs
--at. Written once rather than every frame: it is a scene edit, and nothing about it changes
--while the car is on track.
local GLOW = 2.0

pcall(function()
  for _, name in ipairs(@MESHES@) do
    local screen = ac.findMeshes(name)
    if screen ~= nil then screen:setMaterialProperty('ksEmissive', rgb(GLOW, GLOW, GLOW)) end
  end
end)

--CSP can measure a string, but the call has been spelled both ways across versions and a
--missing one would take the whole dash down with it. Collect whichever exists once, and fall
--back to an estimate from the character count so the screen still draws either way.
local measurers = {}
if ui.measureDWriteText then measurers[#measurers + 1] = ui.measureDWriteText end
if ui.dwriteMeasureText then measurers[#measurers + 1] = ui.dwriteMeasureText end

local function width(str, size)
  for i = 1, #measurers do
    local ok, r = pcall(measurers[i], str, size)
    if ok and r and r.x then return r.x end
  end
  return #str * size * 0.55
end

--Positions are fractions of the canvas, sizes fractions of U. align: 0 from the left,
--1 about the centre, 2 from the right.
local function text(str, size, x, y, colour, align)
  str = tostring(str)
  local px, s = x * W, size * U
  if align == 1 then px = px - width(str, s) / 2
  elseif align == 2 then px = px - width(str, s) end
  ui.dwriteDrawText(str, s, vec2(px, y * H), colour)
end

local function box(x0, y0, x1, y1, colour, rounding)
  ui.drawRectFilled(vec2(x0 * W, y0 * H), vec2(x1 * W, y1 * H), colour, (rounding or 0) * U)
end

local function outline(x0, y0, x1, y1, colour, rounding, thick)
  ui.drawRect(vec2(x0 * W, y0 * H), vec2(x1 * W, y1 * H), colour, (rounding or 0) * U, nil,
    (thick or 0.005) * U)
end

local function line(x0, y0, x1, y1, colour, thick)
  ui.drawLine(vec2(x0 * W, y0 * H), vec2(x1 * W, y1 * H), colour, (thick or 0.005) * U)
end

--Physics-only fields read as nil in some contexts, and a display that throws draws nothing
local function field(name, default)
  local ok, v = pcall(function() return car[name] end)
  if ok and v ~= nil then return v end
  return default
end

local function laptime(ms)
  if not ms or ms <= 0 or ms > 3600000 then return '-:--.-' end
  return string.format('%d:%04.1f', math.floor(ms / 60000), (ms % 60000) / 1000)
end

--Blue cold, green at the tyre's own optimum, amber and then red above it. Against each tyre's
--OPTIMUM rather than a fixed figure, because a road tyre and a slick want different heat.
local function tyreColour(core, optimum)
  local t = core / math.max(optimum, 1)
  if t < 0.80 then return BLUE end
  if t < 1.12 then return GREEN end
  if t < 1.25 then return AMBER end
  return RED
end

--THE REV BAR, as the artwork draws it: vertical strokes whose tops ramp up out of the left
--end and run level from about a third of the way along, and whose feet step up where the RPM
--figure sits beneath them.
local BAR_X0, BAR_X1 = 0.095, 0.634
local STROKES = 72

local function barTop(x)
  local t = math.min(math.max((x - BAR_X0) / (0.300 - BAR_X0), 0), 1)
  return 0.064 + (0.220 - 0.064) * (1 - t) ^ 1.6
end

local function barFoot(x)
  return x < 0.400 and 0.272 or 0.223
end

local function readout(label, value, y)
  text(label, 0.056, 0.685, y, WHITE, 0)
  text(value, 0.058, 0.905, y, WHITE, 2)
end

local function bar(y0, y1, frac, colour, label)
  box(0.683, y0, 0.900, y1, TRACK, 0.010)
  if frac > 0.002 then
    box(0.683, y0, 0.683 + (0.900 - 0.683) * math.min(frac, 1), y1, colour, 0.010)
  end
  if label then
    text(label, 0.046, 0.690, y0 + (y1 - y0) * 0.08, WHITE, 0)
    text(string.format('%.0f', frac * 100), 0.046, 0.895, y0 + (y1 - y0) * 0.08, WHITE, 2)
  end
end

function update(dt)
  display.rect({ pos = vec2(0, 0), size = vec2(W, H), color = BLACK })

  if car == nil then
    return
  end

  --Bahnschrift is the DIN-like face Windows ships, and bold is what the artwork is set in.
  --If either is missing DirectWrite quietly substitutes, so this never fails hard.
  local pushed = pcall(ui.pushDWriteFont, 'Bahnschrift;Weight=Bold')
  if not pushed then pushed = pcall(ui.pushDWriteFont, 'Bahnschrift') end

  local limiter = field('rpmLimiter', 0)
  if limiter <= 0 then limiter = 8000 end
  local rpm = field('rpm', 0)
  local frac = math.min(rpm / limiter, 1)

  --Rev bar: lit up to where the engine is and not drawn at all past it, which is how the
  --screen looks at idle - a few strokes at the left and nothing else
  local pitch = (BAR_X1 - BAR_X0) / STROKES
  local lit = math.floor(frac * STROKES + 0.0001)

  for i = 0, lit - 1 do
    local x = BAR_X0 + i * pitch
    box(x, barTop(x + pitch * 0.5), x + pitch * 0.50, barFoot(x), LIME)
  end

  text('RPM' .. math.floor(rpm + 0.5), 0.066, 0.515, 0.222, WHITE, 1)

  --The grid
  outline(0.095, 0.309, 0.913, 0.938, GRID, 0.022, 0.006)
  line(0.337, 0.309, 0.337, 0.938, GRID, 0.006)
  line(0.667, 0.309, 0.667, 0.938, GRID, 0.006)
  line(0.095, 0.681, 0.913, 0.681, GRID, 0.006)

  --TOP LEFT: lap, last and split, and the four tyres
  text('LAP', 0.046, 0.105, 0.345, BLUE, 0)
  text(laptime(field('lapTimeMs', 0)), 0.050, 0.262, 0.343, WHITE, 2)
  text('LAST', 0.046, 0.105, 0.455, GREEN, 0)
  text(laptime(field('previousLapTimeMs', 0)), 0.050, 0.262, 0.453, WHITE, 2)
  text('SPLIT', 0.046, 0.105, 0.565, RED, 0)

  local best = field('bestLapTimeMs', 0)
  local split = best > 0 and string.format('%+.2f', field('performanceMeter', 0)) or '-.--'
  text(split, 0.050, 0.262, 0.563, WHITE, 2)

  --Front pair over the rear pair, left over left, as they sit on the car
  local cols = { 0.272, 0.303 }
  local rows = { 0.370, 0.510 }
  for i = 0, 3 do
    local x0 = cols[(i % 2) + 1]
    local y0 = rows[math.floor(i / 2) + 1]
    local w = car.wheels and car.wheels[i]
    local core = w and w.tyreCoreTemperature or 0
    local optimum = w and w.tyreOptimumTemperature or 85
    --Outlined, as the artwork draws them, with the heat in both the outline and a
    --dimmer fill - a solid block of colour at this size reads as a blob, not a tyre
    local c = tyreColour(core, optimum)
    box(x0, y0, x0 + 0.024, y0 + 0.100, rgbm(c.r * 0.35, c.g * 0.35, c.b * 0.35, 1), 0.008)
    outline(x0, y0, x0 + 0.024, y0 + 0.100, c, 0.008, 0.005)
  end

  --TOP CENTRE: which aids the car has, lit while they act. AC has no stability control, so
  --ESC is never shown - the way BeamNG shows only what a car is fitted with.
  if field('absMode', 0) > 0 then
    text('ABS', 0.040, 0.500, 0.322, field('absInAction', false) and AMBER or DIM, 1)
  end
  if field('tractionControlMode', 0) > 0 then
    text('TCS', 0.040, 0.615, 0.322, field('tractionControlInAction', false) and AMBER or DIM, 1)
  end

  local g = field('gear', 0)
  text(g == -1 and 'R' or (g == 0 and 'N' or tostring(g)), 0.300, 0.500, 0.365, LIME, 1)

  --TOP RIGHT: the three readouts
  if ELECTRIC then
    --An electric car has no coolant and no oil, and its "fuel" is charge in the wrong unit,
    --so it says so rather than showing numbers that are plausible and false
    local maxCharge = field('maxFuel', 0)
    local charge = maxCharge > 0 and string.format('%.0f%%', field('fuel', 0) / maxCharge * 100) or '--'
    readout('BATT', charge, 0.345)
    readout('WATER', '--', 0.460)
    readout('OIL', '--', 0.575)
  else
    readout('FUEL', string.format('%.0f', field('fuel', 0)), 0.345)
    readout('WATER', string.format('%.0f', field('waterTemperature', 0)), 0.460)
    readout('OIL', string.format('%.0f', field('oilTemperature', 0)), 0.575)
  end

  --BOTTOM LEFT: boost, in the unit the artwork prints beside it
  text('BOOST', 0.050, 0.110, 0.705, WHITE, 0)
  text('Bar', 0.050, 0.325, 0.705, WHITE, 2)
  text(ELECTRIC and '--' or string.format('%.1f', field('turboBoost', 0)), 0.120, 0.216, 0.775, WHITE, 1)

  --BOTTOM CENTRE: road speed
  text(math.floor(field('speedKmh', 0) + 0.5), 0.225, 0.500, 0.690, WHITE, 1)

  --BOTTOM RIGHT: the three bars. The artwork leaves what they show to the car; the pedals are
  --what green, red and blue mean on a race dash, and they move, which is the point of a bar.
  bar(0.705, 0.765, field('gas', 0), GREEN, 'THR')
  bar(0.790, 0.835, field('brake', 0), RED, nil)
  bar(0.860, 0.920, field('clutch', 0), BLUE, 'CLU')

  if pushed then ui.popDWriteFont() end
end
)LUA";

	//THE TOKENS. Spliced in rather than printed, because the script is full of per-cent
	//signs a format string would eat. The powertrain is one flag the script reads, where it
	//used to be two blocks of Lua swapped in here - and the swap once looked for a line ending
	//the raw string did not have, shipped the token itself as a bare line, and took every dash
	//down with a syntax error. One word inside an assignment cannot go wrong that way.
	std::string mesh = "{ ";

	for (size_t m = 0; m < m_ScreenMeshes.size(); m++)
	{
		mesh += m ? ", '" : "'";

		for (size_t c = 0; c < m_ScreenMeshes[m].size(); c++)
		{
			if (m_ScreenMeshes[m][c] == '\'' || m_ScreenMeshes[m][c] == '\\')
			{
				mesh += '\\';
			}

			mesh += m_ScreenMeshes[m][c];
		}

		mesh += "'";
	}

	mesh += " }";

	char w[32], h[32];
	sprintf_s(w, "%d", m_ScreenW);
	sprintf_s(h, "%d", m_ScreenH);

	const struct { const char* token; std::string value; } tokens[] =
	{
		{ "@W@", w }, { "@H@", h },
		{ "@ELECTRIC@", m_IsElectric ? "true" : "false" },
		{ "@MESHES@", mesh }
	};

	for (size_t t = 0; t < sizeof(tokens) / sizeof(tokens[0]); t++)
	{
		const size_t len = strlen(tokens[t].token);

		for (size_t at = lua.find(tokens[t].token); at != std::string::npos;
			at = lua.find(tokens[t].token, at + tokens[t].value.size()))
		{
			lua.replace(at, len, tokens[t].value);
		}
	}

	WriteExportFile(L"extension/dash.lua", lua.c_str(), (int)lua.size());
}


//data/digital_instruments.ini - the shift lights and the dash screen.
//
//AC drives these itself, no CSP needed: a [LED_n] block names a MESH and an RPM to light it
//at, and a [DISPLAY_n] block names a mesh that glows as a screen. 85 installed cars ship one.
//
//Automation gives us both. A race interior fixture carries a strip of LED meshes, one per
//colour - RB_RK_LED_Green, _Yellow, _RED, _Blue, _White - and a screen on abscreen_race. Each
//is its own mesh with its own material, and each survives the material merge as a single
//member group, so the names hold.
//
//ONE LED PER COLOUR, NOT PER BULB. Automation models the strip as a mesh a colour rather than
//a mesh a lamp, so the sequence runs green, yellow, red, blue rather than left to right. That
//is how a colour-banded shift light behaves anyway, and it is what the geometry supports.
//
//The RPM ladder is spread over the top 30% of the rev range - the first colour at 70% of the
//limiter, the last at the limiter itself, which is where the stock files put them (the adess
//runs 3200 to 7000 on a 7500 engine). Everything blinks at the limiter, which is the standard
//over-rev warning.
void AuExpManager::WriteDigitalInstruments()
{
	//Without a limiter there is no ladder to build, and a guessed one would put the lights
	//at the wrong end of the rev range
	if (m_EngineRpmLimit < 1000.0f)
	{
		return;
	}

	//The order a shift light runs in. White first because it is the odd one out and reads as
	//an "on" lamp rather than a warning; blue last because it is the over-rev colour.
	static const char* order[5] = { "_White", "_Green", "_Yellow", "_RED", "_Blue" };

	struct Lamp { std::string mesh; unsigned char r, g, b; };

	std::vector<Lamp> lamps;
	std::string screen;

	for (int slot = 0; slot < 5; slot++)
	{
		for (size_t i = 0; i < m_Model.parts.size(); i++)
		{
			const AuExpKn5::Material& m = m_Model.materials[m_Model.parts[i].material];

			//"Sreen" is Automation's own spelling of a screen backing panel and is not a
			//lamp - it is two triangles of dark green behind the display
			if (m.name.find("LED") == std::string::npos
				|| m.name.find("Sreen") != std::string::npos
				|| m.name.find(order[slot]) == std::string::npos)
			{
				continue;
			}

			Lamp lamp;
			lamp.mesh = m_Model.parts[i].name;
			lamp.r = m.r;
			lamp.g = m.g;
			lamp.b = m.b;
			lamps.push_back(lamp);
			break;
		}
	}

	//WHICH MESH IS THE INSTRUMENT PANEL.
	//
	//Automation names it by its material - abscreen_race on the race interiors - and BeamNG
	//keys on the same thing, swapping that one material for its digidash when the ignition
	//comes on. "screen" case-folded is the rule, and it is a happy accident that Automation
	//spells the little steering-wheel panel "Sreen", because that one is a backing plate and
	//not a display.
	//
	//The BIGGEST such panel wins rather than the first found: a car can carry several, and
	//the main instrument display is the one worth driving.
	int screenPart = -1;
	float screenArea = 0.0f;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		std::string mn = m_Model.materials[m_Model.parts[i].material].name;

		for (size_t c = 0; c < mn.size(); c++)
		{
			mn[c] = (char)tolower((unsigned char)mn[c]);
		}

		if (mn.find("screen") == std::string::npos || m_Model.parts[i].vertices.empty())
		{
			continue;
		}

		const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[i].vertices;

		float lo[3] = { 1e9f, 1e9f, 1e9f };
		float hi[3] = { -1e9f, -1e9f, -1e9f };

		for (size_t k = 0; k < v.size(); k++)
		{
			const float c[3] = { v[k].px, v[k].py, v[k].pz };

			for (int a = 0; a < 3; a++)
			{
				if (c[a] < lo[a]) lo[a] = c[a];
				if (c[a] > hi[a]) hi[a] = c[a];
			}
		}

		//A panel is flat, so its area is the product of its two biggest extents - the
		//smallest of the three is only its thickness and says nothing about how much
		//screen there is to look at
		float e[3] = { hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] };

		int thin = 0;

		for (int a = 1; a < 3; a++)
		{
			if (e[a] < e[thin])
			{
				thin = a;
			}
		}

		float face = 1.0f;

		for (int a = 0; a < 3; a++)
		{
			if (a != thin)
			{
				face *= e[a];
			}
		}

		if (face > screenArea)
		{
			screenArea = face;
			screenPart = (int)i;
			screen = m_Model.parts[i].name;
		}
	}

	MeasureDashScreen(screenPart);

	//EVERY PIECE OF THE SAME DASH, not just the biggest. Automation's standard dash can be built
	//from split pieces - a gear on its own, a speed on its own - and every piece frames its own
	//cell of the SAME layout through its uvs: on the PS Lyft the two pieces sample u 0.32-0.68,
	//v 0.36-0.69 and 0.71-0.98, which are the gear and speed cells of the full dash almost
	//exactly. So one canvas drawn with the whole layout serves all of them, provided the display
	//is told about all of them. Pieces the merge has already joined are one mesh and come once.
	//
	//AND A CAR MAY HAVE MORE THAN ONE PANEL. This used to take the pieces sharing the biggest
	//panel's material name and stop, so a second instrument panel was found, measured against,
	//and then left dark - it is open item 5. Two things make one:
	//
	//  A NUMBERED COPY IS THE SAME MATERIAL. Automation hands instanced materials over as
	//  `abscreen_race` and `abscreen_race_57`, exactly as the 1000R's cabin arrives as
	//  MI_Plastic_Matte and MI_Plastic_Matte_53. Comparing the full name splits one dash in two.
	//
	//  A GENUINELY DIFFERENT PANEL GETS ITS OWN DISPLAY. Both draw the same layout at the same
	//  canvas size, so one script serves them; they are separate blocks because a scriptable
	//  display paints the material of the meshes it names, and two panels are two materials.
	//
	//No car of the 27 exported so far has a second screen material - all nine with a digital
	//dash carry exactly `abscreen_race` - so this is a gap being closed rather than a fault
	//being fixed, and the single-panel path through it is the one that was already there.
	m_ScreenMeshes.clear();
	m_ScreenPanels.clear();
	m_ScreenMesh.clear();

	if (screenPart >= 0)
	{
		std::vector<std::string> bases;
		std::vector<std::string> joined;

		const std::string mainBase = ScreenMaterialBase(
			m_Model.materials[m_Model.parts[screenPart].material].name);

		for (size_t i = 0; i < m_Model.parts.size(); i++)
		{
			if (m_Model.parts[i].vertices.empty())
			{
				continue;
			}

			std::string mn = m_Model.materials[m_Model.parts[i].material].name;
			std::string lower = mn;

			for (size_t c = 0; c < lower.size(); c++)
			{
				lower[c] = (char)tolower((unsigned char)lower[c]);
			}

			if (lower.find("screen") == std::string::npos)
			{
				continue;
			}

			const std::string base = ScreenMaterialBase(mn);

			size_t at = 0;

			while (at < bases.size() && bases[at] != base)
			{
				at++;
			}

			if (at == bases.size())
			{
				//The main panel's group always comes first, so m_ScreenPanels[0] is the dash
				if (base == mainBase && !bases.empty())
				{
					bases.insert(bases.begin(), base);
					joined.insert(joined.begin(), std::string());
					at = 0;
				}
				else
				{
					bases.push_back(base);
					joined.push_back(std::string());
				}
			}

			joined[at] += (joined[at].empty() ? "" : ",") + m_Model.parts[i].name;
			m_ScreenMeshes.push_back(m_Model.parts[i].name);
		}

		m_ScreenPanels = joined;

		if (!m_ScreenPanels.empty())
		{
			m_ScreenMesh = m_ScreenPanels[0];
		}
	}

	WriteDashScreen();

	//THE WARNING LAMPS, BEFORE THE EARLY RETURN BELOW.
	//
	//This call was missing outright: the function was written, built and tested, and nothing ever
	//ran it - so the first car exported with it still had black icons and no telltales.lua at all.
	//Its own test only rebuilt the SCRIPT out of the source and compiled that, which is exactly
	//the half that was working, so it passed throughout.
	//
	//And it goes above the return: a car can carry dash lamps while having neither a lit exterior
	//lamp nor a screen, which is the case that return exists for.
	WriteTellTales();

	//AND WHATEVER THE PARKING BRAKE MOVES. Beside the lamps because it is the same kind of
	//thing - a small car script over a part the model already carries - and because both need
	//the fixtures to have been named, which MergeParts has done by here.
	WriteHandbrakeParts();
	WriteSuspensionScript();

	//AND THE VIEWS F6 CYCLES. Here because the body has been measured by now, which is what
	//every one of them is placed from.
	WriteCameras();

	if (lamps.empty() && screen.empty())
	{
		return;
	}

	std::string ini;

	if (!screen.empty())
	{
		ini += "[DISPLAY_0]\r\n";
		ini += "NAME=" + screen + "\r\n";
		ini += "EMISSIVE=1,1,1\r\n";
		ini += "INTENSITY=1\r\n\r\n";
	}

	for (size_t i = 0; i < lamps.size(); i++)
	{
		//70% of the limiter up to the limiter itself, spread evenly over however many
		//colours the car turned out to have
		const float t = lamps.size() > 1
			? (float)i / (float)(lamps.size() - 1)
			: 0.0f;

		const float rpm = m_EngineRpmLimit * (0.70f + 0.30f * t);

		//The stock files run their emissive around 50 rather than 0-1, so the tint is
		//scaled to put its brightest channel there and keep the colour
		const int peak = (lamps[i].r > lamps[i].g)
			? (lamps[i].r > lamps[i].b ? lamps[i].r : lamps[i].b)
			: (lamps[i].g > lamps[i].b ? lamps[i].g : lamps[i].b);

		const float scale = peak > 0 ? 50.0f / (float)peak : 0.0f;

		ini += Format(
			"[LED_%d]\r\n"
			"OBJECT_NAME=%s\r\n"
			"RPM_SWITCH=%.0f\r\n"
			"EMISSIVE=%.0f,%.0f,%.0f\r\n"
			"DIFFUSE=0.25\r\n"
			"BLINK_SWITCH=%.0f\r\n"
			"BLINK_HZ=5\r\n\r\n",
			(int)i, lamps[i].mesh.c_str(), rpm,
			lamps[i].r * scale, lamps[i].g * scale, lamps[i].b * scale,
			m_EngineRpmLimit);
	}

	WriteExportFile(L"data/digital_instruments.ini", ini.c_str(), (int)ini.size());

	m_DashLeds = (int)lamps.size();
	m_DashScreen = !screen.empty();
}


//data/mirrors.ini - the meshes AC draws a live reflection onto.
//
//THE EXPORTER HAS NEVER WRITTEN THIS FILE, which is the whole reason the mirrors were dead.
//The format is as small as it gets - 98 installed cars have one and between them they use
//exactly ONE key:
//
//    [MIRROR_0]
//    NAME=<mesh>
//
//No position, no angle, no field of view: AC works all of that out from the mesh itself, so
//the only thing that matters is naming the right one. Most cars list two or three.
//
//WHICH MESH. Automation's mirror fixture is several meshes - housing, stalk, bezel, glass -
//and pointing AC at the wrong one paints the reflection onto plastic. Facing the driver is
//necessary but nowhere near sufficient, and picking the biggest one among those was WRONG in
//a way that took a user report to see: it kept choosing the TRIM RING.
//
//A bezel surrounds the glass, so it faces the same way and its bounding box is very slightly
//LARGER - it wins every comparison based on extents. What separates them is that a ring is
//mostly hole. Summing real triangle area and dividing by the box face gives a fill ratio:
//measured 0.37 and 0.31 on bezels, 0.79 to 0.95 on glass, and 1.9 to 2.7 on housings and
//stalks, which wrap and so exceed one face of their own box.
//
//Automation also ships a `MASTER_FixtureMirror` material on the pane itself, which settles it
//outright - but only one of three cars measured had it, so the geometry has to stand alone.
//THE INFOTAINMENT SCREEN - CSP'S ANDROID AUTO, ON THE FIXTURE THE CAR PAINTED `AC_INFO`.
//
//CSP ships a complete head unit in extension/lua/cars/android_auto: navigator, music, radio,
//rear camera, clock, gallery and more. Mod cars plug it in with an include and one section
//naming the display mesh, so nothing has to be written or shipped here but that section. This
//function does the half that has to happen BEFORE the model is written:
//
//WHICH MESH. A paint cannot be traced to a mesh (see WriteMirrorsIni), so the paint picks the
//FIXTURE and the geometry picks the screen within it - the same fill test the mirrors use. A
//screen is a filled flat pane; a bezel is mostly hole and a housing is mostly depth.
//
//ITS OWN UVs. The head unit draws into the mesh's texture coordinates, and Automation's are
//often tiled many times per metre - which would repeat the whole Android screen across the
//panel. So the pane is projected onto its own plane and mapped 0 to 1 exactly once. The
//orientation matters: AC's +X is the car's LEFT (every left-hand-drive car in the library puts
//DRIVEREYES at +X), so across a rearward-facing screen the image runs toward -X, and down
//runs down.
//
//ITS OWN MATERIAL, flat and unstamped. The painted panel's material may be shared with the
//fixture's bezel and cut by the stamp; a stamp cut would pull the uvs back onto the atlas and a
//shared material would merge the screen into its neighbours. `AC_INFO_DISPLAY` avoids "screen"
//deliberately, so the instrument-panel finder cannot mistake it for the dash.
void AuExpManager::SetupInfotainment()
{
	m_InfoW = 0;
	m_InfoH = 0;
	m_InfoReport.clear();

	if (m_InfoPositions.empty())
	{
		return;
	}

	std::set<int> fixtures;

	for (std::set<int>::const_iterator it = m_InfoPositions.begin(); it != m_InfoPositions.end(); ++it)
	{
		const std::map<int, int>::const_iterator at = m_FixtureAlignment.find(*it);

		if (at != m_FixtureAlignment.end())
		{
			fixtures.insert(at->second);
		}
	}

	if (fixtures.empty())
	{
		m_InfoReport = "painted AC_INFO, but that fixture could not be matched to a mesh";
		return;
	}

	int bestPart = -1;
	int bestRank = -1;
	float bestArea = 0.0f;
	float bestFill = 0.0f;

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[p].vertices;
		const std::vector<unsigned short>& idx = m_Model.parts[p].indices;

		if (v.empty() || idx.size() < 3)
		{
			continue;
		}

		const int fixtureIndex = FixtureMeshIndex(m_Model.parts[p].name);

		if (fixtureIndex < 0 || fixtures.find(fixtureIndex) == fixtures.end())
		{
			continue;
		}

		float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };

		for (size_t i = 0; i < v.size(); i++)
		{
			const float c[3] = { v[i].px, v[i].py, v[i].pz };

			for (int a = 0; a < 3; a++)
			{
				if (c[a] < lo[a]) lo[a] = c[a];
				if (c[a] > hi[a]) hi[a] = c[a];
			}
		}

		float e[3] = { hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] };
		int thin = 0;

		for (int a = 1; a < 3; a++)
		{
			if (e[a] < e[thin]) thin = a;
		}

		float boxFace = 1.0f;

		for (int a = 0; a < 3; a++)
		{
			if (a != thin) boxFace *= e[a];
		}

		float realArea = 0.0f;

		for (size_t t = 0; t + 2 < idx.size(); t += 3)
		{
			if (idx[t] >= v.size() || idx[t + 1] >= v.size() || idx[t + 2] >= v.size()) continue;

			const AuExpKn5::Vertex& a = v[idx[t]];
			const AuExpKn5::Vertex& b = v[idx[t + 1]];
			const AuExpKn5::Vertex& c = v[idx[t + 2]];

			const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
			const float wx = c.px - a.px, wy = c.py - a.py, wz = c.pz - a.pz;
			const float cx = uy * wz - uz * wy, cy = uz * wx - ux * wz, cz = ux * wy - uy * wx;

			realArea += 0.5f * sqrtf(cx * cx + cy * cy + cz * cz);
		}

		//A double-sided pane counts both faces; that doubles area and fill alike, so the fill is
		//halved back when it lands where a two-sided plate would.
		float fill = boxFace > 1e-9f ? realArea / boxFace : 0.0f;

		if (fill > 1.5f && fill < 2.3f && m_Model.materials[m_Model.parts[p].material].twoSided)
		{
			fill *= 0.5f;
		}

		const int rank = (fill > 0.50f && fill < 1.50f) ? 1 : 0;

		if (rank > bestRank || (rank == bestRank && realArea > bestArea))
		{
			bestRank = rank;
			bestArea = realArea;
			bestFill = fill;
			bestPart = (int)p;
		}
	}

	if (bestPart < 0)
	{
		m_InfoReport = "painted AC_INFO, but the fixture has no mesh to draw on";
		return;
	}

	AuExpKn5::MeshPart& part = m_Model.parts[bestPart];
	std::vector<AuExpKn5::Vertex>& v = part.vertices;

	//THE PLANE. Normals are summed aligned to the first, so a double-sided pane does not cancel
	//itself out, then turned to face the driver: rearward for an upright screen, up for one lying
	//flat in a console.
	float nx = 0.0f, ny = 0.0f, nz = 0.0f;

	for (size_t i = 0; i < v.size(); i++)
	{
		const float dot = v[i].nx * v[0].nx + v[i].ny * v[0].ny + v[i].nz * v[0].nz;
		const float sign = dot < 0.0f ? -1.0f : 1.0f;

		nx += v[i].nx * sign;
		ny += v[i].ny * sign;
		nz += v[i].nz * sign;
	}

	float len = sqrtf(nx * nx + ny * ny + nz * nz);

	if (len < 1e-4f)
	{
		nx = 0.0f; ny = 0.0f; nz = -1.0f; len = 1.0f;
	}

	nx /= len; ny /= len; nz /= len;

	if (fabsf(nz) >= fabsf(ny))
	{
		if (nz > 0.0f) { nx = -nx; ny = -ny; nz = -nz; }
	}
	else if (ny < 0.0f)
	{
		nx = -nx; ny = -ny; nz = -nz;
	}

	//Across the screen, toward the driver's right - which is -X. Up x normal gives exactly that
	//for a rearward-facing pane; a flat one has no up to cross, so it takes -X directly.
	float ax = nz, ay = 0.0f, az = -nx;
	float alen = sqrtf(ax * ax + az * az);

	if (alen < 1e-4f)
	{
		ax = -1.0f; ay = 0.0f; az = 0.0f; alen = 1.0f;
	}

	ax /= alen; ay /= alen; az /= alen;

	//Up the screen: normal x across
	const float dx = ny * az - nz * ay;
	const float dy = nz * ax - nx * az;
	const float dz = nx * ay - ny * ax;

	float loA = 1e9f, hiA = -1e9f, loD = 1e9f, hiD = -1e9f;

	for (size_t i = 0; i < v.size(); i++)
	{
		const float a = v[i].px * ax + v[i].py * ay + v[i].pz * az;
		const float d = v[i].px * dx + v[i].py * dy + v[i].pz * dz;

		if (a < loA) loA = a;
		if (a > hiA) hiA = a;
		if (d < loD) loD = d;
		if (d > hiD) hiD = d;
	}

	const float wide = hiA - loA;
	const float tall = hiD - loD;

	if (!(wide > 1e-4f) || !(tall > 1e-4f))
	{
		m_InfoReport = "painted AC_INFO, but the chosen mesh has no flat face";
		return;
	}

	//Mapped once, 0 to 1. Texture v runs DOWN, so the top edge of the pane is v = 0.
	for (size_t i = 0; i < v.size(); i++)
	{
		const float a = v[i].px * ax + v[i].py * ay + v[i].pz * az;
		const float d = v[i].px * dx + v[i].py * dy + v[i].pz * dz;

		v[i].u = (a - loA) / wide;
		v[i].v = (hiD - d) / tall;
		v[i].u1 = v[i].u;
		v[i].v1 = v[i].v;
		v[i].tx = ax;
		v[i].ty = ay;
		v[i].tz = az;
	}

	//Its own material: flat, dark, unstamped, untextured. CSP paints over it.
	AuExpKn5::Material display = m_Model.materials[part.material];

	display.name = "AC_INFO_DISPLAY";
	display.r = 8; display.g = 8; display.b = 8;
	display.transparent = false;
	display.alphaTest = false;
	display.opacityTexture = nullptr;
	display.stamped = false;
	display.stampChannel = -1;
	display.stampPriority = false;
	display.useStamp = false;
	display.diffuseTexture = nullptr;
	display.normalTexture = nullptr;
	display.weaveTexture = nullptr;
	display.diffuseIsMask = false;
	display.isPaint = false;
	display.isBodyPaint = false;
	display.brakeDisc = false;
	display.tyre = false;
	display.lightType = -1;
	display.emissiveTint = 0;

	m_Model.materials.push_back(display);
	part.material = (int)m_Model.materials.size() - 1;
	part.transparent = false;

	//THE CANVAS FOLLOWS THE PANEL'S PROPORTIONS, WITHIN WHAT THE HEAD UNIT WILL ACCEPT.
	//
	//A squeezed canvas squeezes every app in it, so the panel's own shape decides the ratio -
	//but CSP's Android Auto refuses a display outright if the size is wrong, and said so on the
	//PS Auris: the screen drew "Display is too large: 1024x1024". Its own checkCompatibility,
	//in extension/lua/cars/android_auto/system.lua, is the specification:
	//
	//    at least 640 x 320, at most 1280 x 800, and never narrower than 4:3
	//
	//This wrote 1024 wide by whatever the panel asked for, which on a square screen is 1024
	//tall - over the 800 ceiling and under the 4:3 floor, so it failed twice over.
	//
	//A panel squarer than 4:3 is widened to 4:3 rather than refused: the picture is then
	//stretched across it, which is the head unit drawing something rather than an error drawn
	//perfectly.
	float aspect = (tall > 1e-6f) ? (wide / tall) : (4.0f / 3.0f);

	if (!(aspect > 4.0f / 3.0f))
	{
		aspect = 4.0f / 3.0f;
	}

	//Widest first, then under the height ceiling, then up to the floor - in that order, because
	//each bound can only be broken by satisfying the one before it.
	float canvasW = 1280.0f;
	float canvasH = canvasW / aspect;

	if (canvasH > 800.0f)
	{
		canvasH = 800.0f;
		canvasW = canvasH * aspect;
	}

	if (canvasW < 640.0f)
	{
		canvasW = 640.0f;
		canvasH = canvasW / aspect;
	}

	if (canvasH < 320.0f)
	{
		canvasH = 320.0f;
	}

	//Even, and inside the bounds AFTER rounding rather than before
	m_InfoW = ((int)(canvasW + 0.5f)) & ~1;
	m_InfoH = ((int)(canvasH + 0.5f)) & ~1;

	if (m_InfoW > 1280) m_InfoW = 1280;
	if (m_InfoH > 800) m_InfoH = 800;

	//AND THE ROUNDING ITSELF CAN BREAK THE 4:3 FLOOR. A square panel comes out 1066.67 by 800,
	//and rounding the width DOWN to an even 1066 leaves it two thirds of a pixel narrower than
	//CSP's test allows - which is a refusal, for a rounding error. The height gives way instead,
	//being the axis with room to spare.
	const int widest = (m_InfoW * 3 / 4) & ~1;

	if (m_InfoH > widest)
	{
		m_InfoH = widest;
	}

	m_InfoReport = Format("%s  %.0f x %.0f mm  fill %.2f  canvas %dx%d%s%s",
		part.name.c_str(), wide * 1000.0f, tall * 1000.0f, bestFill, m_InfoW, m_InfoH,
		(wide > 1e-6f && tall / wide > 0.75f)
			? "  (squarer than the 4:3 the head unit needs, so its picture is stretched)" : "",
		bestRank > 0 ? "" : "  (no flat pane in the fixture - took its largest mesh)");
}


//WHICH FIXTURE MESHES THE CAR PAINTED `AC_MIRROR`, as mesh indices.
//
//RESOLVED BEFORE THE MERGE, not when mirrors.ini is written. Reported on the IMSA Tijdbom
//Vierwiel: its mirror is a mirrored "Basic Cube L" 3D fixture with the paint on its panel, and
//the car got no mirrors.ini at all. MergeParts only kept a mesh apart if its fixture TYPE was
//EFT_MIRROR, so the cube was merged into the bodywork by material, lost its fixture name, and by
//the time this ran there was nothing left with that index to name.
void AuExpManager::ResolveMirrorFixtures()
{
	//Not at parse time either: the script sends list positions and the alignment that turns one
	//into a mesh index is not built until the model is.
	m_MirrorFixtures.clear();

	for (std::set<int>::const_iterator it = m_MirrorPositions.begin();
		it != m_MirrorPositions.end(); ++it)
	{
		const std::map<int, int>::const_iterator at = m_FixtureAlignment.find(*it);

		if (at == m_FixtureAlignment.end())
		{
			continue;
		}

		m_MirrorFixtures.insert(at->second);

		//A MIRRORED FIXTURE IS TWO MIRRORS. Automation lists it once and hands over two meshes,
		//so the alignment names only one of them and the other side's glass stayed a plain
		//panel. The twin is the mesh at the reflected placement - see MirrorOfMesh. Asked only
		//of fixtures the script marked `M`, so a lone mirror never borrows an unpainted
		//neighbour that happens to sit opposite it.
		const size_t line = (size_t)(*it - 1);

		if (*it >= 1 && line < m_FixtureTypeList.size()
			&& m_FixtureTypeList[line].find(" M ") != std::string::npos)
		{
			const int twin = MirrorOfMesh(at->second);

			if (twin >= 0)
			{
				m_MirrorFixtures.insert(twin);
			}
		}
	}

}


//THE FLAKE EACH PAINT CARRIES, PUT ONTO THE MATERIALS WEARING IT.
//
//Automation's paints never reach this side: the DLL is handed materials, and a material carries a
//tint and nothing else. The tint IS the join - it is the sRGB encoding of the paint's own linear
//colour, checked against a real car's dump where LavaMetallic's HSV(3,1,1) arrives as FF3F00 - so
//the script sends each paint's flake keyed by that hex and this matches them up.
//
//Reported 2026-09-17: a metallic body that came out flat and bright in AC against the deep orange
//Automation renders. The colour was right all along; the flake was simply not carried.
void AuExpManager::ApplyPaintFlakes()
{
	m_PaintFlakesApplied = 0;

	if (m_PaintFlakes.empty())
	{
		return;
	}

	for (size_t i = 0; i < m_Model.materials.size(); i++)
	{
		const AuExpKn5::Material& mat = m_Model.materials[i];

		const unsigned int rgb = ((unsigned int)mat.r << 16)
			| ((unsigned int)mat.g << 8) | (unsigned int)mat.b;

		const std::map<unsigned int, float>::const_iterator at = m_PaintFlakes.find(rgb);

		if (at != m_PaintFlakes.end())
		{
			mat.flake = at->second;
			m_PaintFlakesApplied++;
		}

		const std::map<unsigned int, float>::const_iterator shiny = m_PaintShine.find(rgb);

		if (shiny != m_PaintShine.end())
		{
			mat.shine = shiny->second;
		}

		const std::map<unsigned int, float>::const_iterator rough = m_PaintRough.find(rgb);

		if (rough != m_PaintRough.end())
		{
			mat.rough = rough->second;
		}
	}
}


//WHICH MESHES ARE MIRROR GLASS - chosen here, written out by WriteMirrorsIni.
//
//SPLIT FROM THE WRITE, AND MOVED BEFORE THE MODEL. The choice used to be made while mirrors.ini
//was written, after model.kn5 was already on disk, so nothing it learned could reach the mesh.
//It has to now: AC draws the rear view through the glass's own uvs, and Automation's uvs were
//never laid out for that - see LayMirrorUVs.
//A PART'S OWN PLANE: its centre, the two directions it spreads along, and the one it is thin in,
//from the spread of its vertices. Measured in the part's own directions, never the car's - a
//mirror is angled to the driver, and a box on the car's axes reads an angled ring as a plate.
//==== MIRROR GLASS FROM THE RING - BEGIN (compiled on its own by tools/test_mirrorglass.py) ====
//
//THE INNER EDGE OF A RING, in order. Positions are flat x,y,z triples; the ring is its triangles.
//Vertices are welded by position first - a hard edge is two vertices at one point - and then an
//edge used by exactly one triangle is the ring's boundary. A ring has two such loops; the inner
//one is the one nearer the middle, measured across the ring's own plane (u, v about centre).
//Returns false when there is no second loop - a plate, not a ring.
static bool RingInnerLoop(const std::vector<float>& xyz, const std::vector<unsigned short>& tris,
	const float centre[3], const float u[3], const float v[3], std::vector<float>& loopXyz)
{
	const size_t count = xyz.size() / 3;
	std::map<long long, int> weld;
	std::vector<int> id(count, 0);
	std::vector<float> pos;

	for (size_t i = 0; i < count; i++)
	{
		const long long key = (long long)floorf(xyz[i * 3] * 10000.0f + 0.5f) * 4000000000LL
			+ (long long)floorf(xyz[i * 3 + 1] * 10000.0f + 0.5f) * 63241LL
			+ (long long)floorf(xyz[i * 3 + 2] * 10000.0f + 0.5f);
		std::map<long long, int>::iterator at = weld.find(key);

		if (at == weld.end())
		{
			id[i] = (int)(pos.size() / 3);
			weld[key] = id[i];
			pos.push_back(xyz[i * 3]); pos.push_back(xyz[i * 3 + 1]); pos.push_back(xyz[i * 3 + 2]);
		}
		else
		{
			id[i] = at->second;
		}
	}

	std::map<std::pair<int, int>, int> uses;

	for (size_t t = 0; t + 2 < tris.size(); t += 3)
	{
		for (int k = 0; k < 3; k++)
		{
			int a = id[tris[t + k]], b = id[tris[t + (k + 1) % 3]];

			if (a == b)
			{
				continue;
			}

			if (a > b)
			{
				const int s = a; a = b; b = s;
			}

			uses[std::make_pair(a, b)]++;
		}
	}

	std::map<int, std::vector<int> > next;

	for (std::map<std::pair<int, int>, int>::const_iterator e = uses.begin(); e != uses.end(); ++e)
	{
		if (e->second == 1)
		{
			next[e->first.first].push_back(e->first.second);
			next[e->first.second].push_back(e->first.first);
		}
	}

	//Walk the loops
	std::set<int> seen;
	std::vector< std::vector<int> > loops;

	for (std::map<int, std::vector<int> >::const_iterator s = next.begin(); s != next.end(); ++s)
	{
		if (seen.count(s->first))
		{
			continue;
		}

		std::vector<int> loop;
		int prev = -1, at = s->first;

		while (at >= 0 && !seen.count(at))
		{
			seen.insert(at);
			loop.push_back(at);

			int go = -1;
			const std::vector<int>& n = next[at];

			for (size_t k = 0; k < n.size(); k++)
			{
				if (n[k] != prev && !seen.count(n[k]))
				{
					go = n[k];
					break;
				}
			}

			prev = at;
			at = go;
		}

		if (loop.size() >= 3)
		{
			loops.push_back(loop);
		}
	}

	if (loops.size() < 2)
	{
		return false;
	}

	//The inner one: smallest mean distance from the middle, across the ring's plane
	size_t inner = 0;
	double innerR = 1e30;

	for (size_t l = 0; l < loops.size(); l++)
	{
		double sum = 0.0;

		for (size_t k = 0; k < loops[l].size(); k++)
		{
			const float* p = &pos[loops[l][k] * 3];
			const float d[3] = { p[0] - centre[0], p[1] - centre[1], p[2] - centre[2] };
			const float pu = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
			const float pv = d[0] * v[0] + d[1] * v[1] + d[2] * v[2];

			sum += sqrt((double)pu * pu + (double)pv * pv);
		}

		const double r = sum / (double)loops[l].size();

		if (r < innerR)
		{
			innerR = r;
			inner = l;
		}
	}

	loopXyz.clear();

	for (size_t k = 0; k < loops[inner].size(); k++)
	{
		const float* p = &pos[loops[inner][k] * 3];
		loopXyz.push_back(p[0]); loopXyz.push_back(p[1]); loopXyz.push_back(p[2]);
	}

	return true;
}

//A FLAT GLASS FILLING THAT LOOP: the loop laid onto the plane through its own mean depth along
//`n`, pushed `back` metres along -face (behind the bezel), and fanned from its middle. The fan's
//winding is chosen so each triangle faces `face` - the way a viewer looks at the glass from.
static void FlatGlassFromLoop(const std::vector<float>& loop, const float centre[3],
	const float u[3], const float v[3], const float n[3], const float face[3], float back,
	std::vector<float>& xyz, std::vector<unsigned short>& tris)
{
	const size_t count = loop.size() / 3;
	double depth = 0.0;

	for (size_t k = 0; k < count; k++)
	{
		const float d[3] = { loop[k * 3] - centre[0], loop[k * 3 + 1] - centre[1], loop[k * 3 + 2] - centre[2] };
		depth += d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
	}

	depth /= (double)(count ? count : 1);

	const float nf = n[0] * face[0] + n[1] * face[1] + n[2] * face[2];
	const float shift = (float)depth - (nf >= 0.0f ? back : -back);

	xyz.clear();
	tris.clear();

	double mu = 0.0, mv = 0.0;
	std::vector<float> flat;

	for (size_t k = 0; k < count; k++)
	{
		const float d[3] = { loop[k * 3] - centre[0], loop[k * 3 + 1] - centre[1], loop[k * 3 + 2] - centre[2] };
		const float pu = d[0] * u[0] + d[1] * u[1] + d[2] * u[2];
		const float pv = d[0] * v[0] + d[1] * v[1] + d[2] * v[2];

		flat.push_back(pu);
		flat.push_back(pv);
		mu += pu;
		mv += pv;
	}

	mu /= (double)(count ? count : 1);
	mv /= (double)(count ? count : 1);

	//The middle first, then the outline
	for (int k = 0; k < 3; k++)
	{
		xyz.push_back(centre[k] + (float)mu * u[k] + (float)mv * v[k] + shift * n[k]);
	}

	for (size_t k = 0; k < count; k++)
	{
		for (int a = 0; a < 3; a++)
		{
			xyz.push_back(centre[a] + flat[k * 2] * u[a] + flat[k * 2 + 1] * v[a] + shift * n[a]);
		}
	}

	for (size_t k = 0; k < count; k++)
	{
		const unsigned short a = 0;
		unsigned short b = (unsigned short)(1 + k);
		unsigned short c = (unsigned short)(1 + (k + 1) % count);

		const float* pa = &xyz[a * 3];
		const float* pb = &xyz[b * 3];
		const float* pc = &xyz[c * 3];
		const float e1[3] = { pb[0] - pa[0], pb[1] - pa[1], pb[2] - pa[2] };
		const float e2[3] = { pc[0] - pa[0], pc[1] - pa[1], pc[2] - pa[2] };
		const float cr[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
			e1[0] * e2[1] - e1[1] * e2[0] };

		if (cr[0] * face[0] + cr[1] * face[1] + cr[2] * face[2] < 0.0f)
		{
			const unsigned short s = b; b = c; c = s;
		}

		tris.push_back(a);
		tris.push_back(b);
		tris.push_back(c);
	}
}
//==== MIRROR GLASS FROM THE RING - END ====


struct PartPlane
{
	float c[3] = { 0.0f, 0.0f, 0.0f };
	float u[3] = { 1.0f, 0.0f, 0.0f };
	float v[3] = { 0.0f, 1.0f, 0.0f };
	float n[3] = { 0.0f, 0.0f, 1.0f };
	float halfU = 0.0f, halfV = 0.0f;
	bool known = false;
};

static PartPlane PlaneOfPart(const AuExpKn5::MeshPart& part)
{
	PartPlane plane;
	const std::vector<AuExpKn5::Vertex>& v = part.vertices;

	if (v.size() < 3)
	{
		return plane;
	}

	for (size_t i = 0; i < v.size(); i++)
	{
		plane.c[0] += v[i].px;
		plane.c[1] += v[i].py;
		plane.c[2] += v[i].pz;
	}

	for (int k = 0; k < 3; k++)
	{
		plane.c[k] /= (float)v.size();
	}

	double cov[3][3] = { { 0 } };

	for (size_t i = 0; i < v.size(); i++)
	{
		const double d[3] = { v[i].px - plane.c[0], v[i].py - plane.c[1], v[i].pz - plane.c[2] };

		for (int a = 0; a < 3; a++)
		{
			for (int b = 0; b < 3; b++)
			{
				cov[a][b] += d[a] * d[b];
			}
		}
	}

	//The widest direction, then the widest square to it, by power iteration: sixty steps is far
	//more than a few hundred vertices need, and there is no eigen solver in this file to lean on
	double e1[3] = { 1.0, 0.31, 0.17 };
	double e2[3] = { 0.23, 1.0, 0.11 };

	for (int step = 0; step < 60; step++)
	{
		double a[3] = { 0.0, 0.0, 0.0 };
		double b[3] = { 0.0, 0.0, 0.0 };

		for (int r = 0; r < 3; r++)
		{
			for (int k = 0; k < 3; k++)
			{
				a[r] += cov[r][k] * e1[k];
				b[r] += cov[r][k] * e2[k];
			}
		}

		double la = sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);

		if (la < 1e-12)
		{
			return plane;
		}

		for (int k = 0; k < 3; k++)
		{
			e1[k] = a[k] / la;
		}

		const double d = b[0] * e1[0] + b[1] * e1[1] + b[2] * e1[2];

		for (int k = 0; k < 3; k++)
		{
			b[k] -= d * e1[k];
		}

		const double lb = sqrt(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);

		if (lb < 1e-12)
		{
			return plane;
		}

		for (int k = 0; k < 3; k++)
		{
			e2[k] = b[k] / lb;
		}
	}

	for (int k = 0; k < 3; k++)
	{
		plane.u[k] = (float)e1[k];
		plane.v[k] = (float)e2[k];
	}

	plane.n[0] = plane.u[1] * plane.v[2] - plane.u[2] * plane.v[1];
	plane.n[1] = plane.u[2] * plane.v[0] - plane.u[0] * plane.v[2];
	plane.n[2] = plane.u[0] * plane.v[1] - plane.u[1] * plane.v[0];

	float loU = 1e9f, hiU = -1e9f, loV = 1e9f, hiV = -1e9f;

	for (size_t i = 0; i < v.size(); i++)
	{
		const float d[3] = { v[i].px - plane.c[0], v[i].py - plane.c[1], v[i].pz - plane.c[2] };
		const float pu = d[0] * plane.u[0] + d[1] * plane.u[1] + d[2] * plane.u[2];
		const float pv = d[0] * plane.v[0] + d[1] * plane.v[1] + d[2] * plane.v[2];

		loU = pu < loU ? pu : loU;
		hiU = pu > hiU ? pu : hiU;
		loV = pv < loV ? pv : loV;
		hiV = pv > hiV ? pv : hiV;
	}

	plane.halfU = (hiU - loU) * 0.5f;
	plane.halfV = (hiV - loV) * 0.5f;
	plane.known = plane.halfU > 1e-4f && plane.halfV > 1e-4f;
	return plane;
}


//HOW MUCH OF A PART'S SURFACE SITS IN ITS OWN MIDDLE: the share of its area inside the central
//half of its extents. A filled pane - a disc, an ellipse, a rounded rectangle - keeps about a
//third of itself there. A RING keeps none: that is what a bezel is, and it is what the glass
//test took for glass on the PS Lyft, where the ring round an angled mirror filled 0.57 of its
//box on the car's axes - inside the band glass occupies - and 0% of its own middle.
static float MiddleShare(const AuExpKn5::MeshPart& part, const PartPlane& plane)
{
	const std::vector<AuExpKn5::Vertex>& v = part.vertices;
	const std::vector<unsigned short>& idx = part.indices;

	float total = 0.0f, middle = 0.0f;

	for (size_t t = 0; t + 2 < idx.size(); t += 3)
	{
		if (idx[t] >= v.size() || idx[t + 1] >= v.size() || idx[t + 2] >= v.size())
		{
			continue;
		}

		const AuExpKn5::Vertex& a = v[idx[t]];
		const AuExpKn5::Vertex& b = v[idx[t + 1]];
		const AuExpKn5::Vertex& c = v[idx[t + 2]];

		const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
		const float wx = c.px - a.px, wy = c.py - a.py, wz = c.pz - a.pz;
		const float cx = uy * wz - uz * wy, cy = uz * wx - ux * wz, cz = ux * wy - uy * wx;
		const float area = 0.5f * sqrtf(cx * cx + cy * cy + cz * cz);

		const float m[3] = { (a.px + b.px + c.px) / 3.0f - plane.c[0],
			(a.py + b.py + c.py) / 3.0f - plane.c[1], (a.pz + b.pz + c.pz) / 3.0f - plane.c[2] };

		const float pu = m[0] * plane.u[0] + m[1] * plane.u[1] + m[2] * plane.u[2];
		const float pv = m[0] * plane.v[0] + m[1] * plane.v[1] + m[2] * plane.v[2];

		total += area;

		if (fabsf(pu) < plane.halfU * 0.5f && fabsf(pv) < plane.halfV * 0.5f)
		{
			middle += area;
		}
	}

	return total > 1e-9f ? middle / total : 0.0f;
}


void AuExpManager::ChooseMirrors()
{
	m_MirrorMeshes.clear();

	struct Face
	{
		std::string mesh;
		size_t part = 0;
		float x = 0.0f, nz = 1.0f, area = 0.0f;

		//Whether it won on Automation's own mirror material rather than on shape
		bool named = false;

		//2 named glass, 1 a rearward-facing pane, 0 anything else
		int rank = 0;
	};

	//NAMED BY THE CAR, IF THE CAR NAMED ANY. A paint called `AC_MIRROR` on any fixture panel
	//marks that fixture as a mirror, and the script sends the list positions across. The
	//geometry below still picks WHICH mesh of that fixture is the glass, because a panel cannot
	//be traced to a mesh: Automation exposes no GUID-to-material-name table, and a material
	//arrives carrying only its own name.
	//
	//What the paint removes is the choice of FIXTURE, which is where the guessing actually goes
	//wrong - a car with a wing mirror and a rear-view mirror has two `EFT_MIRROR` fixtures and
	//nothing to tell them apart, and a mirror built from some other fixture type is invisible to
	//the type test entirely.
	//
	//One mirror per marked fixture, so a car can mark three. An unmarked car keeps the old
	//left/right pair exactly as it was.
	//Resolved by ResolveMirrorFixtures, before the merge - see there.
	const bool explicitMirrors = !m_MirrorFixtures.empty();

	std::map<int, Face> best;

	m_MirrorCandidates.clear();

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		if (m_Model.parts[p].vertices.empty())
		{
			continue;
		}

		const int fixtureIndex = FixtureMeshIndex(m_Model.parts[p].name);

		if (explicitMirrors)
		{
			if (fixtureIndex < 0
				|| m_MirrorFixtures.find(fixtureIndex) == m_MirrorFixtures.end())
			{
				continue;
			}
		}
		else if (m_Model.parts[p].name.find("EFT_MIRROR") == std::string::npos)
		{
			continue;
		}

		const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[p].vertices;

		float nx = 0.0f, ny = 0.0f, nz = 0.0f, cx = 0.0f;
		float lo[3] = { 1e9f, 1e9f, 1e9f };
		float hi[3] = { -1e9f, -1e9f, -1e9f };

		for (size_t i = 0; i < v.size(); i++)
		{
			nx += v[i].nx;
			ny += v[i].ny;
			nz += v[i].nz;
			cx += v[i].px;

			const float c[3] = { v[i].px, v[i].py, v[i].pz };

			for (int a = 0; a < 3; a++)
			{
				if (c[a] < lo[a]) lo[a] = c[a];
				if (c[a] > hi[a]) hi[a] = c[a];
			}
		}

		const float len = sqrtf(nx * nx + ny * ny + nz * nz);

		if (len < 1e-4f)
		{
			//A CLOSED SHAPE HAS NO FACING. Every face of a box has an opposite, so the sum cancels
			//- and that is exactly what the IMSA Tijdbom Vierwiel's mirror is: a "Basic Cube L"
			//squashed into a plate and painted AC_MIRROR. Skipping it here, before it was even
			//listed, left a marked fixture with nothing and the car with no mirrors.ini, while the
			//mesh itself had been kept apart correctly. A car that MARKED this fixture has already
			//said it is the mirror, so it goes on with no facing and ranks on its surface.
			if (!explicitMirrors)
			{
				continue;
			}

			nx = ny = nz = 0.0f;
		}
		else
		{
			nx /= len; ny /= len; nz /= len;
		}

		cx /= (float)v.size();

		//The two biggest extents, so a flat pane scores above a thin stalk of the same span
		float e[3] = { hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2] };
		int thin = 0;

		for (int a = 1; a < 3; a++)
		{
			if (e[a] < e[thin])
			{
				thin = a;
			}
		}

		float boxFace = 1.0f;

		for (int a = 0; a < 3; a++)
		{
			if (a != thin)
			{
				boxFace *= e[a];
			}
		}

		//THE REAL SURFACE, NOT THE BOUNDING BOX. This is what was picking the trim: a bezel
		//RING has the same bounding box as the glass it surrounds - very slightly bigger,
		//because it goes round the outside - so "biggest box face wins" chose the ring every
		//time. A ring is mostly hole, and summing its triangles says so.
		float realArea = 0.0f;

		const std::vector<unsigned short>& idx = m_Model.parts[p].indices;

		for (size_t t = 0; t + 2 < idx.size(); t += 3)
		{
			if (idx[t] >= v.size() || idx[t + 1] >= v.size() || idx[t + 2] >= v.size())
			{
				continue;
			}

			const AuExpKn5::Vertex& a = v[idx[t]];
			const AuExpKn5::Vertex& b = v[idx[t + 1]];
			const AuExpKn5::Vertex& c = v[idx[t + 2]];

			const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
			const float wx = c.px - a.px, wy = c.py - a.py, wz = c.pz - a.pz;

			const float px = uy * wz - uz * wy;
			const float py = uz * wx - ux * wz;
			const float pz = ux * wy - uy * wx;

			realArea += 0.5f * sqrtf(px * px + py * py + pz * pz);
		}

		//How much of its own footprint the mesh actually fills. A filled flat plate - which
		//is what a mirror is - comes out near 1: measured 0.95 on one car, 0.89 on another,
		//and 0.79 is what a perfect circle in a square box gives, dropping toward 0.6 once
		//the glass is angled to the driver. A bezel ring measured 0.37 and 0.31. A housing
		//or any wrapped 3D shape goes the other way, 1.9 to 2.7, because its surface far
		//exceeds one face of its box.
		const float fill = boxFace > 1e-9f ? realArea / boxFace : 0.0f;

		//AUTOMATION NAMES THE GLASS. `MASTER_FixtureMirror` is a real material on these cars
		//and it is on the pane and nothing else, so when it is present it settles the
		//question outright. It is not always present - two of three cars measured had no
		//such material on the mirror at all - which is why the geometric test above has to
		//stand on its own rather than being a tie-breaker.
		const std::string& mirrorMat = m_Model.materials[m_Model.parts[p].material].name;
		const bool namedGlass = mirrorMat.find("Mirror") != std::string::npos
			|| mirrorMat.find("MIRROR") != std::string::npos;

		//Kept for the report whether it wins or not - if the pick is wrong, this is the
		//list that says which mesh should have won
		m_MirrorCandidates.push_back(Format("%s  facing %.2f  real %.4f m2  box %.4f m2  fill %.2f  x %+.3f  %s%s",
			m_Model.parts[p].name.c_str(), nz, realArea, boxFace, fill, cx,
			mirrorMat.c_str(), namedGlass ? "  NAMED-GLASS" : ""));

		//ONE ENTRY PER MARKED FIXTURE, or left and right when nothing is marked.
		const int group = explicitMirrors ? fixtureIndex : (cx >= 0.0f ? 0 : 1);

		//A pane, not a ring and not a housing.
		//
		//THE CEILING WAS 1.50 AND A HOUSING GOT UNDER IT. Reported 2026-09-17: the PS Auris'
		//interior mirror reflected off its SHELL. That fixture's housing fills 1.47 of its own
		//box - a wrapped shape, but not wrapped enough - so it ranked as a pane and then won on
		//being four times the area of the glass beside it.
		//
		//Measured over every mirror this exporter has chosen correctly, fourteen of them across
		//the fleet: the glass fills 0.69 to 0.99, and nothing correct comes near 1. The housings
		//on the same cars read 1.16, 1.47 and 1.9 to 2.7. So the two populations separate
		//cleanly and the ceiling belongs just above the glass, not halfway between.
		const bool paneShaped = fill > 0.50f && fill < 1.10f;

		//RANKED RATHER THAN GATED, so a marked fixture always yields something. Automation's own
		//mirror material settles it outright; failing that a rearward-facing pane; failing that
		//the largest real surface in the fixture. An UNMARKED car keeps the old gate, where
		//producing nothing is the right answer for a fixture that holds no glass.
		const int rank = namedGlass ? 2 : ((nz < -0.30f && paneShaped) ? 1 : 0);

		if (!explicitMirrors && rank == 0)
		{
			continue;
		}

		const std::map<int, Face>::const_iterator at = best.find(group);

		const bool better = at == best.end()
			|| rank > at->second.rank
			|| (rank == at->second.rank && realArea > at->second.area);

		if (better)
		{
			Face face;
			face.mesh = m_Model.parts[p].name;
			face.part = p;
			face.x = cx;
			face.nz = nz;
			face.area = realArea;
			face.named = namedGlass;
			face.rank = rank;
			best[group] = face;
		}
	}

	//A RING IS NOT THE GLASS, AND THE GLASS MAY NOT BE A MESH OF ITS OWN.
	//
	//Reported 2026-09-21 on the PS Lyft: the reflection sat on the thin outline round the mirror
	//while the glass stayed grey. Its fixture has four meshes - housing, chrome, indicator lens,
	//and a dark grey bezel ring - and the GLASS IS NONE OF THEM: it is a patch of the chrome
	//mesh, which also carries the cap and the trim. Picking whole meshes, the test could only
	//fall to the ring, which is angled enough to pass for a plate on the car's axes.
	//
	//So a winner with nothing in its middle is taken for what it is - the frame round the glass
	//- and the glass is cut out of whichever mesh of the same fixture fills that hole: the
	//triangles inside the ring's outline, in its plane, facing the way it faces. The indicator
	//lens that sits on many mirrors is left alone, since Automation calls it a lamp.
	for (std::map<int, Face>::iterator it = best.begin(); it != best.end(); ++it)
	{
		Face& face = it->second;
		const PartPlane ring = PlaneOfPart(m_Model.parts[face.part]);

		if (!ring.known || MiddleShare(m_Model.parts[face.part], ring) >= 0.10f)
		{
			continue;
		}

		const int fixture = FixtureMeshIndex(face.mesh);

		size_t source = (size_t)-1;
		float sourceArea = 0.0f;
		bool sourceShiny = false;
		std::vector<size_t> sourceTris;

		//A patch too small to be the glass is not cut: better the ring than a sliver of trim.
		//A quarter of the hole is well below any glass measured, and well above what the housing
		//puts there (0.0011 m2 against the chrome's 0.0214 on the Lyft).
		const float hole = 3.14159265f * ring.halfU * ring.halfV;

		for (size_t p = 0; p < m_Model.parts.size(); p++)
		{
			const AuExpKn5::MeshPart& part = m_Model.parts[p];

			if (p == face.part || part.vertices.empty() || FixtureMeshIndex(part.name) != fixture
				|| part.material < 0 || (size_t)part.material >= m_Model.materials.size()
				|| m_Model.materials[part.material].lightType >= 0)
			{
				continue;
			}

			//Mirrored fixtures share an index with their twin on the other side, so the side
			//has to agree as well
			float side = 0.0f;

			for (size_t i = 0; i < part.vertices.size(); i++)
			{
				side += part.vertices[i].px;
			}

			if ((side >= 0.0f) != (face.x >= 0.0f))
			{
				continue;
			}

			float area = 0.0f;
			std::vector<size_t> tris;

			for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
			{
				const unsigned short ia = part.indices[t], ib = part.indices[t + 1],
					ic = part.indices[t + 2];

				if (ia >= part.vertices.size() || ib >= part.vertices.size()
					|| ic >= part.vertices.size())
				{
					continue;
				}

				const AuExpKn5::Vertex& a = part.vertices[ia];
				const AuExpKn5::Vertex& b = part.vertices[ib];
				const AuExpKn5::Vertex& c = part.vertices[ic];

				const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
				const float wx = c.px - a.px, wy = c.py - a.py, wz = c.pz - a.pz;
				const float cx = uy * wz - uz * wy, cy = uz * wx - ux * wz, cz = ux * wy - uy * wx;
				const float len = sqrtf(cx * cx + cy * cy + cz * cz);

				if (len < 1e-12f)
				{
					continue;
				}

				const float m[3] = { (a.px + b.px + c.px) / 3.0f - ring.c[0],
					(a.py + b.py + c.py) / 3.0f - ring.c[1], (a.pz + b.pz + c.pz) / 3.0f - ring.c[2] };

				const float pu = m[0] * ring.u[0] + m[1] * ring.u[1] + m[2] * ring.u[2];
				const float pv = m[0] * ring.v[0] + m[1] * ring.v[1] + m[2] * ring.v[2];
				const float pw = m[0] * ring.n[0] + m[1] * ring.n[1] + m[2] * ring.n[2];

				//Inside the ring's outline - an ellipse just short of its outer edge - within
				//three centimetres of its plane, and facing along its normal either way round
				const float eu = pu / (ring.halfU * 0.9f), ev = pv / (ring.halfV * 0.9f);
				const float facing = (cx * ring.n[0] + cy * ring.n[1] + cz * ring.n[2]) / len;

				if (eu * eu + ev * ev < 1.0f && fabsf(pw) < 0.03f && fabsf(facing) > 0.7f)
				{
					area += 0.5f * len;
					tris.push_back(t);
				}
			}

			//THE GLASS IS CHROME. Of the rings found on the installed cars, four fixtures have
			//had glass behind them, and every one was a chrome material: FixtureOpaque_Chrome_001
			//three times, ChromeFixture once. It matters where TWO patches fill the hole - the
			//BASEDWORKS has brushed steel at 91% and chrome at 89%, a backing plate behind the
			//glass - and the larger is the wrong one. So among patches big enough to be glass, a
			//chrome or mirror material wins, and area only decides between equals.
			if (area < hole * 0.25f)
			{
				continue;
			}

			const std::string& mat = m_Model.materials[part.material].name;
			const bool shiny = mat.find("Chrome") != std::string::npos
				|| mat.find("chrome") != std::string::npos
				|| mat.find("Mirror") != std::string::npos
				|| mat.find("MIRROR") != std::string::npos;

			if (source == (size_t)-1 || (shiny && !sourceShiny)
				|| (shiny == sourceShiny && area > sourceArea))
			{
				sourceArea = area;
				sourceShiny = shiny;
				source = p;
				sourceTris.swap(tris);
			}
		}

		//THE GLASS IS BUILT FLAT ACROSS THE RING'S OPENING, not cut out of the chrome.
		//
		//Reported 2026-11-29 on the PS Lyft: the mirrors looked broken inside. The cut below
		//takes the chrome mesh's triangles inside the ring's outline that face EITHER way, so it
		//also took the back of the curved cap behind the glass: measured on the export, a patch
		//41 mm deep (-34 to +7 mm off the ring's plane) filling 83% of the hole, and the reflection
		//was drawn across that. A mirror is flat. The ring's own INNER EDGE is the opening's exact
		//outline, so the glass is that outline laid flat in the ring's plane, 2 mm behind the
		//bezel, facing rearward - the way a mirror is looked into. The chrome triangles that were
		//standing in for the glass still come out, so nothing curved shows in front of it. The
		//cut stays as the fallback for a ring whose inner edge cannot be traced.
		std::vector<float> ringXyz;
		const AuExpKn5::MeshPart& ringPart = m_Model.parts[face.part];

		for (size_t k = 0; k < ringPart.vertices.size(); k++)
		{
			ringXyz.push_back(ringPart.vertices[k].px);
			ringXyz.push_back(ringPart.vertices[k].py);
			ringXyz.push_back(ringPart.vertices[k].pz);
		}

		std::vector<float> opening;
		const bool traced = RingInnerLoop(ringXyz, ringPart.indices, ring.c, ring.u, ring.v, opening);

		if (source == (size_t)-1 && !traced)
		{
			m_MirrorCandidates.push_back(Format("%s is a RING with no glass found inside it - kept, "
				"which will reflect on the frame", face.mesh.c_str()));
			continue;
		}

		if (source == (size_t)-1)
		{
			//No chrome behind it to stand in for the glass - the ring's own material carries it
			source = face.part;
			sourceTris.clear();
		}

		//THE CUT. The glass keeps the source's material and everything else about it; only its
		//triangles move. The source keeps its vertices - an unused vertex costs a few bytes -
		//and loses those triangles.
		AuExpKn5::MeshPart glass = m_Model.parts[source];
		glass.name = m_Model.parts[source].name + "_GLASS";
		glass.vertices.clear();
		glass.indices.clear();

		std::map<unsigned short, unsigned short> remap;
		std::vector<bool> taken(m_Model.parts[source].indices.size() / 3 + 1, false);

		for (size_t k = 0; k < sourceTris.size(); k++)
		{
			const size_t t = sourceTris[k];
			taken[t / 3] = true;

			for (int corner = 0; corner < 3; corner++)
			{
				const unsigned short old = m_Model.parts[source].indices[t + corner];
				const std::map<unsigned short, unsigned short>::const_iterator at = remap.find(old);

				if (at != remap.end())
				{
					glass.indices.push_back(at->second);
					continue;
				}

				const unsigned short fresh = (unsigned short)glass.vertices.size();
				remap[old] = fresh;
				glass.vertices.push_back(m_Model.parts[source].vertices[old]);
				glass.indices.push_back(fresh);
			}
		}

		std::vector<unsigned short> kept;

		for (size_t t = 0; t + 2 < m_Model.parts[source].indices.size(); t += 3)
		{
			if (!taken[t / 3])
			{
				kept.push_back(m_Model.parts[source].indices[t]);
				kept.push_back(m_Model.parts[source].indices[t + 1]);
				kept.push_back(m_Model.parts[source].indices[t + 2]);
			}
		}

		m_Model.parts[source].indices.swap(kept);

		if (traced)
		{
			//Rearward is -z here: the glass the shape test picks faces -0.97 along it
			static const float toward[3] = { 0.0f, 0.0f, -1.0f };

			std::vector<float> flatXyz;
			std::vector<unsigned short> flatTris;

			FlatGlassFromLoop(opening, ring.c, ring.u, ring.v, ring.n, toward, 0.002f, flatXyz, flatTris);

			const float nf = ring.n[0] * toward[0] + ring.n[1] * toward[1] + ring.n[2] * toward[2];
			const float sign = nf >= 0.0f ? 1.0f : -1.0f;

			AuExpKn5::Vertex model = m_Model.parts[source].vertices.empty()
				? AuExpKn5::Vertex() : m_Model.parts[source].vertices[0];

			glass.vertices.clear();
			glass.indices = flatTris;

			for (size_t k = 0; k + 2 < flatXyz.size(); k += 3)
			{
				AuExpKn5::Vertex vert = model;
				vert.px = flatXyz[k]; vert.py = flatXyz[k + 1]; vert.pz = flatXyz[k + 2];
				vert.nx = ring.n[0] * sign; vert.ny = ring.n[1] * sign; vert.nz = ring.n[2] * sign;
				vert.tx = ring.u[0]; vert.ty = ring.u[1]; vert.tz = ring.u[2];
				vert.u = 0.0f; vert.v = 0.0f; vert.u1 = 0.0f; vert.v1 = 0.0f;
				glass.vertices.push_back(vert);
			}

			//The area it covers, against the ring's opening it was traced from
			double area = 0.0;

			for (size_t t = 0; t + 2 < flatTris.size(); t += 3)
			{
				const float* a = &flatXyz[flatTris[t] * 3];
				const float* b = &flatXyz[flatTris[t + 1] * 3];
				const float* c = &flatXyz[flatTris[t + 2] * 3];
				const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
				const float e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
				const float cr[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2],
					e1[0] * e2[1] - e1[1] * e2[0] };
				area += 0.5 * sqrt((double)cr[0] * cr[0] + (double)cr[1] * cr[1] + (double)cr[2] * cr[2]);
			}

			m_MirrorCandidates.push_back(Format("%s is a RING (nothing in its middle) - the glass was "
				"built flat across its opening instead: %u points round the inner edge, %.4f m2, 2 mm "
				"behind the bezel, carrying %s's material%s", face.mesh.c_str(),
				(unsigned int)(opening.size() / 3), area, m_Model.parts[source].name.c_str(),
				sourceTris.empty() ? "" : " (the chrome patch that stood in for it was taken out)"));
		}
		else
		{
			m_MirrorCandidates.push_back(Format("%s is a RING (nothing in its middle) - the glass was cut "
				"out of %s instead: %u triangles, %.4f m2, filling %.0f%% of the ring's hole",
				face.mesh.c_str(), m_Model.parts[source].name.c_str(), (unsigned int)sourceTris.size(),
				sourceArea, 100.0f * sourceArea / hole));
		}

		m_Model.parts.push_back(glass);
		face.part = m_Model.parts.size() - 1;
		face.mesh = glass.name;
	}

	for (std::map<int, Face>::const_iterator it = best.begin(); it != best.end(); ++it)
	{
		LayMirrorUVs(m_Model.parts[it->second.part], it->second.x);
		m_MirrorMeshes.push_back(it->second.mesh);
	}
}


//THE GLASS'S UVS, RE-LAID THE WAY KUNOS LAY THEM.
//
//AC renders the rear view once, into one wide strip, and every mirror on the car samples its own
//window of that strip through its own uvs. Automation's uvs mean nothing of the kind. Reported on
//the IMSA Tijdbom Vierwiel: once its painted cube was finally in mirrors.ini, the reflection came
//out stretched upward until it was useless. The cube is a plate 0.11 m wide and 0.17 m tall whose
//uvs covered 0.47 of a unit across and 0.10 down - a tall pane sampling a short, wide patch.
//
//Measured off three stock cars rather than guessed (mx5 nd, 911 gt3 r 2016, both side mirrors and
//the interior one):
//
//    v covers the glass's full HEIGHT, top -1 to bottom 0, on every mirror
//    u runs along the glass sideways, increasing toward +X (the car's left)
//    one unit of u covers 3.3 to 4.4 times the metres one unit of v does - the strip is ~4:1
//    left mirror  u 0.57..0.94 and 0.65..0.96    right  0.08..0.45 and 0.04..0.35
//    interior     u 0.00..1.00
//
//So v is fitted to the height, u is scaled from that at 4:1 so the image keeps its proportions,
//and the window is centred where Kunos centre theirs for that side. A window too wide for its
//room is squeezed to fit rather than run off the strip.
void AuExpManager::LayMirrorUVs(AuExpKn5::MeshPart& part, float centreX)
{
	std::vector<AuExpKn5::Vertex>& v = part.vertices;
	const std::vector<unsigned short>& idx = part.indices;

	if (v.empty() || idx.size() < 3)
	{
		return;
	}

	//WHICH WAY THE GLASS FACES, sign-free. The area-weighted outer product of the face normals has
	//the glass normal as its largest axis - on a curved pane and on a closed plate alike, where a
	//plain sum of normals cancels to nothing.
	double N[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };

	for (size_t t = 0; t + 2 < idx.size(); t += 3)
	{
		if (idx[t] >= v.size() || idx[t + 1] >= v.size() || idx[t + 2] >= v.size())
		{
			continue;
		}

		const AuExpKn5::Vertex& a = v[idx[t]];
		const AuExpKn5::Vertex& b = v[idx[t + 1]];
		const AuExpKn5::Vertex& c = v[idx[t + 2]];

		const double ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
		const double wx = c.px - a.px, wy = c.py - a.py, wz = c.pz - a.pz;

		//Twice the area times the unit normal, so n n^T below is weighted by area squared -
		//which only sharpens the preference for the big faces
		const double cross[3] = { uy * wz - uz * wy, uz * wx - ux * wz, ux * wy - uy * wx };

		for (int r = 0; r < 3; r++)
		{
			for (int k = 0; k < 3; k++)
			{
				N[r][k] += cross[r] * cross[k];
			}
		}
	}

	double n[3] = { 0.0, 0.0, 1.0 };

	for (int it = 0; it < 50; it++)
	{
		double next[3] = { 0, 0, 0 };

		for (int r = 0; r < 3; r++)
		{
			for (int k = 0; k < 3; k++)
			{
				next[r] += N[r][k] * n[k];
			}
		}

		const double len = sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);

		if (len < 1e-20)
		{
			break;
		}

		for (int r = 0; r < 3; r++)
		{
			n[r] = next[r] / len;
		}
	}

	//Sideways along the glass: up crossed with the normal, pointed toward +X as Kunos' +u is.
	//A pane lying flat has no sideways from that, and takes the car's own X.
	double h[3] = { n[2], 0.0, -n[0] };
	double hl = sqrt(h[0] * h[0] + h[2] * h[2]);

	if (hl < 0.2)
	{
		h[0] = 1.0; h[1] = 0.0; h[2] = 0.0;
	}
	else
	{
		h[0] /= hl; h[2] /= hl;
	}

	if (h[0] < 0.0)
	{
		h[0] = -h[0]; h[2] = -h[2];
	}

	//Up along the glass: the normal crossed with sideways, pointed up
	double w[3] = { n[1] * h[2] - n[2] * h[1], n[2] * h[0] - n[0] * h[2], n[0] * h[1] - n[1] * h[0] };
	const double wl = sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]);

	if (wl < 1e-9)
	{
		return;
	}

	for (int r = 0; r < 3; r++)
	{
		w[r] /= wl;
	}

	if (w[1] < 0.0)
	{
		w[0] = -w[0]; w[1] = -w[1]; w[2] = -w[2];
	}

	double hLo = 1e30, hHi = -1e30, wLo = 1e30, wHi = -1e30;

	for (size_t i = 0; i < v.size(); i++)
	{
		const double along = v[i].px * h[0] + v[i].py * h[1] + v[i].pz * h[2];
		const double upward = v[i].px * w[0] + v[i].py * w[1] + v[i].pz * w[2];

		if (along < hLo) hLo = along;
		if (along > hHi) hHi = along;
		if (upward < wLo) wLo = upward;
		if (upward > wHi) wHi = upward;
	}

	const double height = wHi - wLo;

	if (height < 1e-4)
	{
		return;
	}

	//Where this side's window sits on the strip, and how far either way it may reach. Within
	//15 cm of the centreline is a rear-view mirror and gets the whole strip.
	const double STRIP_ASPECT = 4.0;
	const bool middle = centreX > -0.15f && centreX < 0.15f;
	const double uCentre = middle ? 0.5 : (centreX > 0.0f ? 0.78 : 0.22);
	const double uRoom = middle ? 0.49 : 0.21;

	double uPerMetre = 1.0 / (STRIP_ASPECT * height);
	const double halfSpan = 0.5 * (hHi - hLo) * uPerMetre;

	if (halfSpan > uRoom)
	{
		uPerMetre *= uRoom / halfSpan;
	}

	const double hMid = 0.5 * (hLo + hHi);

	for (size_t i = 0; i < v.size(); i++)
	{
		const double along = v[i].px * h[0] + v[i].py * h[1] + v[i].pz * h[2];
		const double upward = v[i].px * w[0] + v[i].py * w[1] + v[i].pz * w[2];

		v[i].u = (float)(uCentre + (along - hMid) * uPerMetre);
		v[i].v = (float)(-(upward - wLo) / height);
	}

	part.uvLocked = true;
}


void AuExpManager::WriteMirrorsIni()
{
	if (m_MirrorMeshes.empty())
	{
		return;
	}

	std::string ini;

	for (size_t n = 0; n < m_MirrorMeshes.size(); n++)
	{
		ini += Format("[MIRROR_%d]\r\nNAME=%s\r\n\r\n", (int)n, m_MirrorMeshes[n].c_str());
	}

	WriteExportFile(L"data/mirrors.ini", ini.c_str(), (int)ini.size());

	m_MirrorCount = (int)m_MirrorMeshes.size();
}


//The visible end of the exhaust, when the system itself is switched off.
//
//AddExhaust hands over one array holding "piping, catalytic converter, mufflers and exhaust tip
//fixture (if present)", and the Exhaust checkbox was dropping all of it. That checkbox exists
//because pipework under the floor is never seen; a tailpipe sticking out of the back panel is,
//and on a car with no EFT_EXHAUST fixture this is the ONLY place it comes from.
//
//WHICH MESH IS THE TIP: the one that reaches the end of the line. The path runs from the
//manifold back, so its last point is the exit, and anything whose box comes within a handspan
//of that point is the visible end rather than pipework. A quarter of a metre is generous
//enough for a big oval tip and far short of the silencer ahead of it.
void AuExpManager::CaptureExhaustTip(const AuCarExpMesh* mesh,
	const AuCarExpArray<AuCarExpVector>& points)
{
	if (!mesh || mesh->GetVertexCount() == 0 || points.GetCount() == 0)
	{
		return;
	}

	//EITHER END OF THE LINE IS AN END OF THE LINE.
	//
	//This used to test the last point only, on the assumption that the path runs from the
	//manifold backwards. Nothing in the SDK promises that, and a car whose path is handed
	//over the other way round would be measured against its own manifold and keep nothing -
	//which is exactly what one car here did. Test both ends and take the nearer.
	//
	//The cost of being wrong is small in one direction and large in the other: a stray
	//length of pipe near the manifold is under the floor and never seen, while a missing
	//tailpipe is a hole in the back of the car.
	const AuCarExpVector& head = points[0];
	const AuCarExpVector& tail = points[points.GetCount() - 1];

	const AuCarExpVector lo = mesh->GetMin();
	const AuCarExpVector hi = mesh->GetMax();

	const float boxLo[3] = { lo.x, lo.y, lo.z };
	const float boxHi[3] = { hi.x, hi.y, hi.z };

	const float ends[2][3] =
	{
		{ head.x, head.y, head.z },
		{ tail.x, tail.y, tail.z },
	};

	//Nearest point of the mesh's box to each end, per axis, in centimetres
	float gap = -1.0f;
	float perEnd[2] = { 0.0f, 0.0f };

	for (int e = 0; e < 2; e++)
	{
		float d2 = 0.0f;

		for (int a = 0; a < 3; a++)
		{
			const float d = ends[e][a] < boxLo[a] ? boxLo[a] - ends[e][a]
				: (ends[e][a] > boxHi[a] ? ends[e][a] - boxHi[a] : 0.0f);

			d2 += d * d;
		}

		perEnd[e] = sqrtf(d2);

		if (gap < 0.0f || d2 < gap)
		{
			gap = d2;
		}
	}

	//Every candidate goes on the list whether it is taken or not. Which ones were rejected
	//is the half of the picture the counts never showed.
	ExhaustCandidate candidate;

	candidate.minX = lo.x; candidate.maxX = hi.x;
	candidate.minY = lo.y; candidate.maxY = hi.y;
	candidate.minZ = lo.z; candidate.maxZ = hi.z;
	candidate.gapHead = perEnd[0];
	candidate.gapTail = perEnd[1];
	candidate.verts = mesh->GetVertexCount();
	candidate.kept = gap <= 25.0f * 25.0f;

	m_ExhaustCandidates.push_back(candidate);

	//Kept for the report whether or not this mesh is taken, so a car that keeps nothing
	//still says how close it came
	m_ExhaustMeshesOffered++;

	if (m_ExhaustNearestGap < 0.0f || gap < m_ExhaustNearestGap)
	{
		m_ExhaustNearestGap = gap;
	}

	m_ExhaustPathKnown = true;

	for (int a = 0; a < 3; a++)
	{
		m_ExhaustPathHead[a] = ends[0][a];
		m_ExhaustPathTail[a] = ends[1][a];
	}

	//25 cm, and the SDK works in centimetres
	if (gap > 25.0f * 25.0f)
	{
		return;
	}

	CaptureExtraMesh(mesh, "EXHAUST");

	m_ExhaustTipMeshes++;
}


//Where an exhaust LINE ends, for flames.ini when there is no exhaust FIXTURE.
//
//The exhaust arrives twice over: as EFT_EXHAUST fixtures, which is what flames.ini normally
//uses, and as this - a line of points with the pipework attached. Not every car has the
//fixture. The Group C car through here has visible twin tailpipes and no EFT_EXHAUST at all,
//so it got no flames, and reading the fixture list alone said the car had no exhaust, which
//was wrong.
//
//The LAST point is the tailpipe exit: the array runs along the line from the manifold back.
//One call per line, so a car with two systems gives two tips, which is the same shape the
//fixture path produces and needs no special casing downstream.
void AuExpManager::CaptureExhaustPath(const AuCarExpArray<AuCarExpVector>& points, bool endsInOutlet)
{
	if (points.GetCount() == 0)
	{
		return;
	}

	const AuCarExpVector& tip = points[points.GetCount() - 1];

	const float x = tip.x * 0.01f;
	const float y = tip.y * 0.01f;
	const float z = tip.z * 0.01f;

	//A point, not a box. Flames.ini wants a position and a size, and the size a pipe's
	//BORE would give is not in this data - so a small box stands in, and the flame comes
	//out at the default width rather than at a measured one.
	AeroDevice device;

	device.minX = x - 0.02f;
	device.maxX = x + 0.02f;
	device.minY = y - 0.02f;
	device.maxY = y + 0.02f;
	device.minZ = z;
	device.maxZ = z + 0.04f;

	//WHERE THE LINE WAS HEADING WHEN IT RAN OUT, which is where the gases leave. The last
	//segment, not the whole line: an exhaust bends, and the run from the manifold says
	//nothing about the angle of the tip.
	if (points.GetCount() >= 2)
	{
		const AuCarExpVector& before = points[points.GetCount() - 2];

		float dx = (tip.x - before.x);
		float dy = (tip.y - before.y);
		float dz = (tip.z - before.z);

		const float len = sqrtf(dx * dx + dy * dy + dz * dz);

		//A doubled-up final point says nothing, so it is left at the default
		if (len > 1.0f)
		{
			device.dirX = dx / len;
			device.dirY = dy / len;
			device.dirZ = dz / len;
			device.dirKnown = true;
		}
	}

	m_ExhaustPathTips.push_back(device);

	//The whole line, for the test in DropExhaustPathsEndingInsideTheSystem
	std::vector<float> path;
	path.reserve(points.GetCount() * 3);

	for (unsigned int i = 0; i < points.GetCount(); i++)
	{
		path.push_back(points[i].x * 0.01f);
		path.push_back(points[i].y * 0.01f);
		path.push_back(points[i].z * 0.01f);
	}

	m_ExhaustPaths.push_back(path);
	m_ExhaustPathOutlet.push_back(endsInOutlet);
}


//A FLAME BELONGS AT AN OPENING, AND AN OPENING IS WHERE THE PIPE STOPS.
//
//CaptureExhaustPath takes the last point of each path Automation hands over and calls it a
//tailpipe. Usually it is. On one car it was a point inside the transmission tunnel, 2.9 m
//forward of the real exit, and the car drove around with a flame coming out of its door.
//
//The first rule tried for this was WHERE the point sat - keep it if it is near the rear, a
//side, or under the floor. That is wrong, and the user said so: some cars have ROOF STACKS,
//and a monster truck legitimately had four flames including a pair well forward of the axle
//midpoint. Every "an exhaust would never come out THERE" intuition tested so far has failed.
//
//So the test is not about the car at all. An exhaust ends at its end, so a tip is real unless
//some OTHER path carries on past it - measured along that tip's own direction, which is what
//lets a side pipe ignore the rear pipes sitting inboard of it, and a roof stack ignore
//everything below. A path that stops short of another one is a junction, not an opening.
//
//The margin has to clear the stagger between twin tailpipes, which is centimetres, while
//catching a path that gave up metres early. Its own points are excluded, so a U-bend doubling
//back on itself cannot reject its own tip. And if the rule would throw everything away it is
//abandoned wholesale, because a car with pipes and no flames is worse than a misplaced one.
void AuExpManager::DropExhaustPathsEndingInsideTheSystem()
{
	const float MARGIN = 0.30f;

	//AUTOMATION SAYS SO NOW. Since SDK interface 32 every line comes with endsInOutlet: false
	//when it converges into another line instead of reaching a tip. That is the exact question
	//the geometry below was guessing at, so its answer wins. The guess stays for the one case
	//the flag cannot help - every line saying it has no outlet - because a car with pipes and
	//no flames is worse than a misplaced one.
	if (m_ExhaustPathOutlet.size() == m_ExhaustPathTips.size() && !m_ExhaustPathTips.empty())
	{
		std::vector<AeroDevice> outlets;

		for (size_t i = 0; i < m_ExhaustPathTips.size(); i++)
		{
			if (m_ExhaustPathOutlet[i])
			{
				outlets.push_back(m_ExhaustPathTips[i]);
			}
		}

		if (!outlets.empty())
		{
			m_ExhaustPathsDropped = (int)(m_ExhaustPathTips.size() - outlets.size());
			m_ExhaustDroppedByFlag = true;
			m_ExhaustPathTips = outlets;
			return;
		}
	}

	if (m_ExhaustPathTips.size() < 2 ||
		m_ExhaustPaths.size() != m_ExhaustPathTips.size())
	{
		return;
	}

	std::vector<AeroDevice> kept;

	for (size_t i = 0; i < m_ExhaustPathTips.size(); i++)
	{
		const AeroDevice& tip = m_ExhaustPathTips[i];

		if (!tip.dirKnown)
		{
			kept.push_back(tip);
			continue;
		}

		const float x = (tip.minX + tip.maxX) * 0.5f;
		const float y = (tip.minY + tip.maxY) * 0.5f;
		const float z = tip.minZ;

		const float here = x * tip.dirX + y * tip.dirY + z * tip.dirZ;

		float beyond = 0.0f;

		for (size_t p = 0; p < m_ExhaustPaths.size(); p++)
		{
			if (p == i)
			{
				continue;
			}

			const std::vector<float>& other = m_ExhaustPaths[p];

			for (size_t v = 0; v + 2 < other.size(); v += 3)
			{
				const float along = other[v] * tip.dirX
					+ other[v + 1] * tip.dirY
					+ other[v + 2] * tip.dirZ;

				if (along - here > beyond)
				{
					beyond = along - here;
				}
			}
		}

		if (beyond <= MARGIN)
		{
			kept.push_back(tip);
		}
	}

	if (!kept.empty() && kept.size() != m_ExhaustPathTips.size())
	{
		m_ExhaustPathsDropped = (int)(m_ExhaustPathTips.size() - kept.size());
		m_ExhaustPathTips = kept;
	}
}


//data/flame_presets.ini - what actually makes a car's flames "version 2".
//
//NOT a header flag. Content Manager's test is this, from CarFlamesRepair.cs:
//
//    hasFlames = flames.ini has any [FLAME_n] section
//    if (!hasFlames || flame_presets.ini content length != 0) return null;   // no complaint
//
//so a car counts as the second version PURELY by having a non-empty flame_presets.ini.
//VERSION= in the flames.ini header is read by nobody; an earlier attempt at this wrote one
//and it changed nothing, which is how the rule came to be read from the source instead.
//
//It matters twice over, because the texture test keys off the same answer:
//
//    regex = firstVersion ? "^\d+\.png$" : "^[flx]\d+\.dds$"
//
//A car CM still thinks is version one has to have a NUMBERED PNG in texture/flames, and the
//eleven shared .dds files do not satisfy it - which is why "flames textures missing" stayed
//up after they were copied in. Writing this file flips the test to the .dds names, and the
//same copy then passes.
//
//The contents are the stock preset table: three puffs each for the start, end, loop and
//flash phases of a backfire, with a colour, a size and an offset down the pipe. Generic
//values, the same for every car, and nothing to do with this one.
void AuExpManager::WriteFlamePresets()
{
	static const char* presets = R"INI([HEADER]
SIZE_MULT=1

[PRESET_START_0]
TRIGGER=0
OFFSET=0.0,0.0,0.02
SIZE=0.05
TYPE=0
RGB=255,180,15,0.2

[PRESET_START_1]
TRIGGER=1
OFFSET=0.0,0.0,0.1
SIZE=0.1
TYPE=1
RGB=255,120,20,0.07

[PRESET_START_2]
TRIGGER=2
OFFSET=0.0,0.0,0.08
SIZE=0.07
TYPE=0
RGB=255,120,20,0.08

[PRESET_END_0]
TRIGGER=4
OFFSET=0.0,0.0,0.02
SIZE=0.06
TYPE=1
RGB=255,190,0,0.1

[PRESET_END_1]
TRIGGER=2
OFFSET=0.0,0.0,0.06
SIZE=0.04
TYPE=1
RGB=255,190,0,0.07

[PRESET_END_2]
TRIGGER=0
OFFSET=0.0,0.0,0.1
SIZE=0.04
TYPE=2
RGB=255,190,0,0.05

[PRESET_LOOP_0]
TRIGGER=0
OFFSET=0.01,-0.00,0.18
SIZE=0.13
TYPE=1
RGB=128,50,0,0.1

[PRESET_LOOP_1]
TRIGGER=1
OFFSET=0.015,-0.02,0.26
SIZE=0.13
TYPE=1
RGB=128,50,0,0.06

[PRESET_LOOP_2]
TRIGGER=2
OFFSET=0.03,-0.04,0.35
SIZE=0.15
TYPE=2
RGB=128,50,0,0.05

[PRESET_FLASH_0]
TRIGGER=2
OFFSET=0.0,0.0,0.00
SIZE=0.04
TYPE=0
RGB=255,90,0,0.01

[PRESET_FLASH_1]
TRIGGER=1
OFFSET=0.0,0.0,0.03
SIZE=0.04
TYPE=0
RGB=255,90,0,0.006

[PRESET_FLASH_2]
TRIGGER=0
OFFSET=0.0,0.0,0.06
SIZE=0.06
TYPE=1
RGB=255,90,10,0.01
)INI";

	WriteExportFile(L"data/flame_presets.ini", presets, (int)strlen(presets));
}


//content/cars/<car>/texture/flames - the textures the flame effect draws with.
//
//WITHOUT THESE THE GAME CRASHES. A car that has flames.ini but no texture/flames folder
//takes the renderer down with it, which is what Content Manager means by "Flames textures
//missing - it was all right before, but now it will cause game to crash". The exporter has
//been writing flames.ini since the exhaust work and shipping no textures at all.
//
//The set is fixed: 62 of the 64 installed cars that have the folder carry exactly these
//eleven files, and every one of them is BYTE IDENTICAL from car to car - they are shared
//effect textures that happen to be stored per car rather than centrally.
//
//Copied from a car the user already owns, at export time. The same rule as the sound bank
//and the driver pose: nothing Kunos made ships with this exporter.
bool AuExpManager::CopyFlameTextures()
{
	static const wchar_t* needed[] = {
		L"f2.dds", L"f3.dds", L"f4.dds",
		L"l3.dds", L"l4.dds", L"l6.dds",
		L"x0.dds", L"x1.dds", L"x5.dds", L"x7.dds", L"x8.dds"
	};

	const int count = (int)(sizeof(needed) / sizeof(needed[0]));

	std::wstring best, bestName;
	unsigned long long bestBytes = 0;

	std::vector<std::wstring> roots;

	FindAcRoots(roots);

	for (size_t r = 0; r < roots.size(); r++)
	{
		const std::wstring cars = roots[r] + L"\\content\\cars\\";

		WIN32_FIND_DATAW found;
		HANDLE search = FindFirstFileW((cars + L"*").c_str(), &found);

		if (search == INVALID_HANDLE_VALUE)
		{
			continue;
		}

		do
		{
			if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				|| found.cFileName[0] == L'.')
			{
				continue;
			}

			const std::wstring from = cars + found.cFileName + L"\\texture\\flames\\";

			//All or nothing - a car with a partial folder is no use, and finding out
			//halfway through would leave our own folder half written.
			//
			//SMALLEST COMPLETE SET WINS. These are shared effect textures, but not every
			//car carries the stock ones: mod cars ship upscaled replacements under the same
			//names, and the first donor found was one of those - 1.4 MB apiece against the
			//stock 16 KB, which is 7 MB of somebody else's rework bolted onto every export.
			//Smallest is a reliable proxy for the original.
			bool complete = true;
			unsigned long long bytes = 0;

			for (int i = 0; i < count && complete; i++)
			{
				WIN32_FILE_ATTRIBUTE_DATA info;

				complete = GetFileAttributesExW((from + needed[i]).c_str(),
					GetFileExInfoStandard, &info) != 0;

				if (complete)
				{
					bytes += ((unsigned long long)info.nFileSizeHigh << 32)
						| info.nFileSizeLow;
				}
			}

			if (!complete)
			{
				continue;
			}

			if (!best.empty() && bytes >= bestBytes)
			{
				continue;
			}

			best = from;
			bestName = found.cFileName;
			bestBytes = bytes;

		}
		while (FindNextFileW(search, &found));

		FindClose(search);
	}

	if (best.empty())
	{
		return false;
	}

	CreateDirectory((m_ExportDirectory + L"\\texture").c_str(), nullptr);
	CreateDirectory((m_ExportDirectory + L"\\texture\\flames").c_str(), nullptr);

	const std::wstring to = m_ExportDirectory + L"\\texture\\flames\\";

	int copied = 0;

	for (int i = 0; i < count; i++)
	{
		if (CopyFileW((best + needed[i]).c_str(), (to + needed[i]).c_str(), FALSE))
		{
			copied++;
		}
	}

	if (copied != count)
	{
		return false;
	}

	m_FlameTextureSource = bestName;
	m_FlameTextureBytes = bestBytes;

	return true;
}


//data/flames.ini - where the backfire comes out.
//
//AC's own format, and CSP's new flames read the same file: a [HEADER] and one [FLAME_n] per
//pipe, each a POSITION and a DIRECTION. The stock cars that ship it unpacked - the Lancia
//037, the Adess LMP - carry values like POSITION=-0.43,0.19,-1.90 with DIRECTION=0,0,-0.5.
//
//THE POSITION IS IN THE GRAPHICS MODEL'S SPACE, not relative to the CG like car.ini's fuel
//tank. Two things say so: the Y values across the stock files sit at 0.16 to 0.19, which is
//an exhaust height above the road and nonsense as a CG offset - that would put the pipe two
//thirds of a metre up - and the file carries EDIT_MODE and EDIT_STATE for AC's own in-game
//editor, which places flames by eye on the model.
//
//So the exhaust boxes are lifted onto the ground datum exactly as the body is, and the flame
//goes at the REAR FACE of each pipe rather than its centre, pointing back.
//
//This does not need the exhaust MESH exported - the fixture is measured whether or not the
//Exhaust checkbox is on, so a car with the mesh switched off still gets its flames.
//Does a ray run into a wheel? Slab test against the wheel's box, with the tyre given its real
//width and radius rather than a guess.
//
//A box rather than a cylinder because the flame only has to MISS, and the box is the larger of
//the two - clearing it clears the tyre. The margin keeps a flame from grazing the sidewall.
static bool RayHitsWheel(const float* p, const float* d, float reach,
	float planeX, float halfWidth, float radius, float axleZ)
{
	const float margin = 0.02f;

	const float lo[3] =
	{
		planeX - halfWidth - margin,
		-margin,
		axleZ - radius - margin
	};

	const float hi[3] =
	{
		planeX + halfWidth + margin,
		radius * 2.0f + margin,
		axleZ + radius + margin
	};

	float tMin = 0.0f;
	float tMax = reach;

	for (int a = 0; a < 3; a++)
	{
		if (d[a] > -1e-6f && d[a] < 1e-6f)
		{
			//Parallel to this pair of faces - either inside them for the whole ray or never
			if (p[a] < lo[a] || p[a] > hi[a])
			{
				return false;
			}

			continue;
		}

		float t0 = (lo[a] - p[a]) / d[a];
		float t1 = (hi[a] - p[a]) / d[a];

		if (t0 > t1)
		{
			const float swap = t0; t0 = t1; t1 = swap;
		}

		if (t0 > tMin) tMin = t0;
		if (t1 < tMax) tMax = t1;

		if (tMin > tMax)
		{
			return false;
		}
	}

	return true;
}


void AuExpManager::WriteFlamesIni()
{
	//AN ELECTRIC CAR DOES NOT SPIT FLAME. It has no exhaust and nothing burning to come out of
	//one, so this is skipped whole - and with it flame_presets.ini and the flame textures,
	//which are only written once the file below actually exists.
	//
	//The car may still MODEL a pipe: a body or a fixture can have one whether or not anything
	//goes through it, and Automation's own geometry is where the tips below come from. That is
	//why the exhaust geometry is left alone and only the fire is removed.
	if (m_IsElectric)
	{
		//AND REMOVE ANY LEFT BY AN EARLIER EXPORT. Exporting again writes over the car in place
		//rather than emptying the folder first, so a file this build no longer produces simply
		//stays - and AC reads what is on disk, not what was written today. The first electric
		//export after this fix still spat flame for exactly that reason: flames.ini was
		//nineteen minutes older than everything beside it.
		//
		//Only these two, by exact name, and only for an electric car. The flame TEXTURES are
		//deliberately left: they are inert without a flames.ini, and the dangerous direction is
		//the other one - a flames.ini with no textures crashes the game.
		//
		//FORWARD SLASHES DELIBERATELY. Win32 takes them in a path, and they cannot be mangled
		//by an escape - which is precisely how the first attempt at this failed: it was written
		//with single backslashes, so `` became a form feed, the path was nonsense and the
		//delete failed silently while everything around it looked correct.
		DeleteFileW((m_ExportDirectory + L"/data/flames.ini").c_str());
		DeleteFileW((m_ExportDirectory + L"/data/flame_presets.ini").c_str());
		return;
	}

	//The fixture is the better source - it is a real box with a real bore. The path is the
	//fallback for a car that has pipes but no EFT_EXHAUST fixture.
	DropExhaustPathsEndingInsideTheSystem();

	const std::vector<AeroDevice>& tips =
		m_ExhaustTips.empty() ? m_ExhaustPathTips : m_ExhaustTips;

	m_FlamesFromPath = m_ExhaustTips.empty() && !m_ExhaustPathTips.empty();

	if (tips.empty())
	{
		return;
	}

	//The SAME lift the model writer applies to the body (groundKnown, not the narrower
	//from-the-hub flag) - otherwise a car whose datum came from a tyre gets its flames
	//sunk into the road by the ride height.
	float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

	//BUT A PATH IS NOT IN THE MESHES' SPACE. The line's points arrive in the same ground-based
	//space as the wheel matrices, while `groundY` is the road in the space the mesh VERTICES use,
	//and the two sit about 30 cm apart vertically. Lifting a path tip as if it were a vertex
	//counted that gap twice: the R271's flame came out at 0.883 m, 0.304 above its own tailpipe,
	//whose mesh puts it at 0.579. In the matrices' space the road is simply a hub less its radius -
	//the rear hub by preference, since that is the end the pipes are usually at.
	if (m_FlamesFromPath)
	{
		for (int axle = 1; axle >= 0; axle--)
		{
			const float radius = axle == 0 ? m_Geometry.wheelRadiusFront : m_Geometry.wheelRadiusRear;

			if (m_WheelMatrixKnown[axle] && radius > 0.05f)
			{
				lift = -(m_TyreMatrix[axle][1] - radius);
				break;
			}
		}
	}

	std::string out;

	out += "[HEADER]\n";
	out += "EDIT_MODE=0\n";

	//SHORTER, at the user's request 2026-09-08, and to the fleet's own median.
	//
	//The note here used to say "the stock files run 36 to 100, middling". Re-measured over
	//all 81 readable flames.ini and that is not the range the fleet uses:
	//
	//    INTENSITY   min 0   p25 13   MEDIAN 30   p75 60   max 3500
	//
	//70 sat above the p75 and at more than double the median, on a value Automation tells
	//us nothing about - so there was never a reason for it to be high.
	out += "INTENSITY=30\n";
	out += "EDIT_BIG=0\n";
	out += "EDIT_STATE=4\n";
	out += "BURN_FUEL_MULT=10\n";
	out += "FLASH_THRESHOLD=7\n";

	//The wheels, in AC's space, for the clearance test below. The shift has already put the
	//axle midpoint on the origin, so the axles sit at plus and minus half the wheelbase.
	const float halfBase = m_Geometry.wheelbase > 0.5f ? m_Geometry.wheelbase * 0.5f : 0.0f;

	for (size_t i = 0; i < tips.size(); i++)
	{
		const AeroDevice& pipe = tips[i];

		//WHICH WAY THE PIPE POINTS, measured at capture. Straight back only as a fallback,
		//which is what every car used to get.
		float dir[3] = { pipe.dirX, pipe.dirY, pipe.dirZ };

		{
			const float len = sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);

			if (!pipe.dirKnown || len < 1e-4f)
			{
				dir[0] = 0.0f; dir[1] = 0.0f; dir[2] = -1.0f;
			}
			else
			{
				dir[0] /= len; dir[1] /= len; dir[2] /= len;
			}
		}

		//THE FACE THE GASES LEAVE THROUGH, which is wherever the direction exits the box.
		//This used to be pipe.minZ flat, which is the exit face only for a pipe that fires
		//backwards; for a side pipe it is the far end from the outlet.
		const float centre[3] =
		{
			(pipe.minX + pipe.maxX) * 0.5f,
			(pipe.minY + pipe.maxY) * 0.5f,
			(pipe.minZ + pipe.maxZ) * 0.5f
		};

		const float half[3] =
		{
			(pipe.maxX - pipe.minX) * 0.5f,
			(pipe.maxY - pipe.minY) * 0.5f,
			(pipe.maxZ - pipe.minZ) * 0.5f
		};

		float step = 0.0f;

		for (int a = 0; a < 3; a++)
		{
			if (dir[a] > 1e-4f || dir[a] < -1e-4f)
			{
				const float t = half[a] / (dir[a] < 0.0f ? -dir[a] : dir[a]);

				if (step <= 0.0f || t < step)
				{
					step = t;
				}
			}
		}

		float pos[3] =
		{
			centre[0] + dir[0] * step,
			centre[1] + dir[1] * step + lift,
			centre[2] + dir[2] * step + m_Geometry.bodyShiftZ
		};

		//AND KEEP IT OUT OF THE WHEELS.
		//
		//Following the pipe is not enough on its own. A side pipe runs fore-and-aft along the
		//flank with the rear wheel directly behind it, so its own axis still fires into solid
		//rubber - on the car this was found on, 189 mm of it. A real side-exit car sends the
		//gases out and slightly up, so that is what is tried: outboard first, then tilted up
		//on top of that, taking the FIRST heading that clears so a pipe that was already fine
		//is left exactly as it was.
		int steeredYaw = 0;
		int steeredPitch = 0;

		if (halfBase > 0.5f)
		{
			const float reach = 0.6f;
			const float outSign = pos[0] < 0.0f ? -1.0f : 1.0f;

			const int yaws[] = { 0, 10, 20, 30, 40, 50, 60, 70 };
			const int pitches[] = { 0, 15, 30 };

			bool clear = false;

			for (int pi = 0; pi < 3 && !clear; pi++)
			{
				for (int yi = 0; yi < 8 && !clear; yi++)
				{
					const float ya = (float)yaws[yi] * 3.14159265f / 180.0f;
					const float pa = (float)pitches[pi] * 3.14159265f / 180.0f;

					//Yaw about the vertical, in the outboard sense
					float cand[3] =
					{
						dir[0] * cosf(ya) - dir[2] * sinf(ya) * outSign,
						dir[1],
						dir[0] * sinf(ya) * outSign + dir[2] * cosf(ya)
					};

					if (pitches[pi] != 0)
					{
						//Tilt up, keeping the heading it already has
						const float h = sqrtf(cand[0] * cand[0] + cand[2] * cand[2]);

						if (h > 1e-6f)
						{
							cand[0] = cand[0] / h * cosf(pa);
							cand[2] = cand[2] / h * cosf(pa);
							cand[1] = sinf(pa);
						}
					}

					bool blocked = false;

					for (int axle = 0; axle < 2 && !blocked; axle++)
					{
						const float radius = axle == 0 ? m_Geometry.wheelRadiusFront
							: m_Geometry.wheelRadiusRear;

						const float width = axle == 0 ? m_Geometry.tyreWidthFront
							: m_Geometry.tyreWidthRear;

						if (radius < 0.05f)
						{
							continue;
						}

						const float plane = HalfTrack(axle);
						const float halfWidth = width > 0.02f ? width * 0.5f : 0.12f;
						const float axleZ = axle == 0 ? halfBase : -halfBase;

						for (int side = 0; side < 2 && !blocked; side++)
						{
							blocked = RayHitsWheel(pos, cand, reach,
								side == 0 ? plane : -plane, halfWidth, radius, axleZ);
						}
					}

					if (!blocked)
					{
						dir[0] = cand[0]; dir[1] = cand[1]; dir[2] = cand[2];
						steeredYaw = yaws[yi];
						steeredPitch = pitches[pi];
						clear = true;
					}
				}
			}
		}

		//RECESSED UP THE PIPE, not sitting on the tip.
		//
		//The user: "AC cars have their exhausts starting from inside of them, we only do it
		//from the exit" - so all of our flame protrudes while theirs emerges from the pipe,
		//and ours reads as far longer for the same flame.
		//
		//MEASURED over 123 rear flames on cars with a readable collider, taking the collider's
		//tail as the back of the car:
		//
		//    forward of the tail   p25 +0.046   MEDIAN +0.175   p75 +1.217 m
		//    recessed more than 2 cm: 99 of 123, or 80%
		//
		//So it is what almost every car does. The fleet MEDIAN is 0.175 m and that was tried
		//first; the user found it too deep and asked for 0.1, which sits between the fleet's
		//p25 of 0.046 and that median. Moved back along the flame's OWN direction, which is
		//the pipe axis where one was measured, so a side-exit pipe recesses sideways into its
		//own bore rather than straight forward into the boot.
		const float RECESS = 0.10f;

		const float x = pos[0] - dir[0] * RECESS;
		const float y = pos[1] - dir[1] * RECESS;
		const float z = pos[2] - dir[2] * RECESS;

		{
			wchar_t note[256];

			swprintf_s(note, L"    flame %d  at %.3f,%.3f,%.3f  pointing %+.2f,%+.2f,%+.2f"
				L"  %s%s\n",
				(int)i, x, y, z, dir[0], dir[1], dir[2],
				pipe.dirKnown ? L"measured off the pipe" : L"no pipe axis, so straight back",
				steeredYaw == 0 && steeredPitch == 0 ? L""
					: (steeredPitch == 0 ? L", steered outboard to clear a wheel"
						: L", steered outboard and up to clear a wheel"));

			m_FlameNote += note;
		}

		char block[512];

		sprintf_s(block,
			"\n[FLAME_%d]\n"
			"POSITION=%.4f,%.4f,%.4f\n"
			"DIRECTION=%.4f,%.4f,%.4f\n"
			"VSIZE_START=%.2f\n"
			"VSIZE_END=%.2f\n"
			"LSIZE=0.05\n"
			"IS_LEFT=%d\n"
			"GROUP=0\n",
			(int)i, x, y, z,
			//HALF the magnitude the fleet uses - median 1.000 across 125 flames, p25 1.000.
			//This comment used to claim 0.5 was what "every stock file uses", which the
			//measurement contradicts. Kept at 0.5 on purpose: it is the shorter end, and
			//shorter is what was asked for.
			dir[0] * 0.5f, dir[1] * 0.5f, dir[2] * 0.5f,
			//Scaled off the pipe's own bore, within what the stock files use
			(pipe.maxX - pipe.minX) > 0.02f ? 0.15f : 0.10f,
			0.05f,
			//+X IS THE CAR'S LEFT, as everywhere else in this file. This was `x < 0`, the one
			//place the rule ran backwards. Kunos' own Maserati 250F sets IS_LEFT=1 on its
			//+0.26 flame and 0 on its -0.26 one, and the careful mods (488 GT3, 911 GT3, 333SP)
			//agree.
			x > 0.0f ? 1 : 0);

		out += block;
	}

	const std::wstring path = m_ExportDirectory + L"\\data\\flames.ini";

	std::ofstream file(path.c_str(), std::ios::binary);

	if (file.is_open())
	{
		file.write(out.c_str(), (std::streamsize)out.size());
		m_FlameCount = (int)tips.size();
		NoteWritten(L"data/flames.ini");

		//ONLY once the file is actually there. A car with no flames.ini needs neither of
		//these, and the crash this avoids is caused by having the flames without the rest
		file.close();
		WriteFlamePresets();
		CopyFlameTextures();
	}
}


//ui/cm_paintshop.json - Content Manager's paint shop.
//
//CM recolours a car by REPLACING A TEXTURE, so every entry names one DDS. That only gives a
//useful control if a surface has a texture to itself, which is exactly what this exporter's
//texture sharing already arranges: a material with no diffuse map gets a flat swatch of its
//tint, and materials with the SAME tint share one swatch. So the car's paint collapses to one
//texture per colour, which is the palette a person would want to edit.
//
//Measured on the test car: 13 paint materials, 5 textures - blue over 72,144 triangles, then
//black, white, cyan and red. Five entries, not thirteen.
//
//The format is the plain array the stock cars use - the aston martin's is four lines and
//works. Ordered by how much of the car each covers, so the body colour is first.
void AuExpManager::WritePaintShop()
{
	if (m_Model.materials.empty())
	{
		return;
	}

	struct PaintGroup
	{
		int texture = -1;
		unsigned int triangles = 0;
		unsigned char r = 255, g = 255, b = 255;

		//1 paint, 2 the metal family. Metal is offered because its txMaps values are what
		//make bare metal read as metal rather than as grey paint, and those are the sliders
		//CM puts on a paint shop entry - so this is the way to tune them per material
		//without another export.
		int shop = 1;

		//The texture the entry rewrites. For paint that is the group's own detail map, where
		//its colour and flake live; for metal it is still the flat swatch.
		std::string paintTexture;
	};

	std::vector<PaintGroup> groups;

	//EVERY mesh list, not just parts. A wheel, a caliper or a suspension arm can be painted
	//a body colour too - the test car's cyan lives entirely on the running gear, and walking
	//parts alone dropped it from the list while its texture sat in the model unclaimed.
	std::vector<const AuExpKn5::MeshPart*> everyMesh;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		everyMesh.push_back(&m_Model.parts[i]);
	}

	for (int c = 0; c < 4; c++)
	{
		for (size_t w = 0; w < m_Model.wheels[c].size(); w++)
		{
			everyMesh.push_back(&m_Model.wheels[c][w]);
		}

		for (size_t w = 0; w < m_Model.susp[c].size(); w++)
		{
			everyMesh.push_back(&m_Model.susp[c][w]);
		}
	}

	for (size_t i = 0; i < everyMesh.size(); i++)
	{
		const AuExpKn5::Material& m = m_Model.materials[everyMesh[i]->material];

		//The model writer's own classification, so this is the same decision the shader was
		//chosen from rather than a second guess at what counts as paint.
		//
		//A material that brought a REAL diffuse map is skipped whatever its class: an entry
		//rewrites the texture it names, and doing that to carbon weave or a patterned lens
		//would paint over the picture. Only the flat tint swatches are offered.
		const int shop = strcmp(m.shadeClass, "paint") == 0 ? 1
			: (AuExpKn5::IsMetalClass(m.shadeClass) ? 2 : 0);

		//A CARBON PAINT IS NOT OFFERED. The entry rewrites the texture it names with a flat colour
		//and CM's own flakes, and for a carbon paint that texture is the weave.
		if (shop == 0 || m.textureIndex < 0 || m.diffuseTexture != nullptr || m.fibre)
		{
			continue;
		}

		//The checkbox gates the ENTRIES only. The per-group maps textures and the texture
		//separation behind them are written either way, so the model is the same whichever
		//way the box is set and only the json changes - which means turning it on later
		//needs no re-export of anything else to make sense.
		if (shop == 2 && !m_MetalInPaintShop)
		{
			continue;
		}

		size_t g = 0;

		while (g < groups.size() && groups[g].texture != m.textureIndex)
		{
			g++;
		}

		if (g == groups.size())
		{
			PaintGroup fresh;
			fresh.texture = m.textureIndex;
			fresh.r = m.r;
			fresh.g = m.g;
			fresh.b = m.b;
			fresh.shop = shop;

			//Paint keeps its colour in the detail map now - the writer says which one, since
			//the biggest group is the one that gets the plain name CM's LOD rule looks for
			if (shop == 1 && m.detailTexture[0] != 0)
			{
				fresh.paintTexture = m.detailTexture;
			}
			else
			{
				char swatch[64];
				sprintf_s(swatch, "mat_%d.dds", m.textureIndex);
				fresh.paintTexture = swatch;
			}

			groups.push_back(fresh);
		}

		groups[g].triangles += (unsigned int)(everyMesh[i]->indices.size() / 3);
	}

	if (groups.empty())
	{
		return;
	}

	//Paint before metal, and biggest area first within each, so the body colour is the one
	//at the top of CM's list and the trim follows the paint
	for (size_t a = 0; a + 1 < groups.size(); a++)
	{
		for (size_t b = a + 1; b < groups.size(); b++)
		{
			const bool better = groups[b].shop != groups[a].shop
				? groups[b].shop < groups[a].shop
				: groups[b].triangles > groups[a].triangles;

			if (better)
			{
				const PaintGroup swap = groups[a];
				groups[a] = groups[b];
				groups[b] = swap;
			}
		}
	}

	std::string json = "[\n";

	for (size_t i = 0; i < groups.size(); i++)
	{
		char entry[512];

		//The first is the body by area. The rest are numbered rather than named, because
		//nothing in Automation says which panel a colour belongs to - CM shows the default
		//colour as a swatch, which identifies them better than a guessed label would.
		char label[64];

		int seen = 0;

		for (size_t k = 0; k < i; k++)
		{
			if (groups[k].shop == groups[i].shop)
			{
				seen++;
			}
		}

		if (groups[i].shop == 2)
		{
			sprintf_s(label, "Metal %d", seen + 1);
		}
		else if (seen == 0)
		{
			strcpy_s(label, "Body paint");
		}
		else
		{
			sprintf_s(label, "Paint %d", seen + 1);
		}

		sprintf_s(entry,
			"%s    {\n"
			"        \"type\": \"carPaint\",\n"
			"        \"name\": \"%s\",\n"
			"        \"texture\": \"%s\",\n"
			"        \"mapsTexture\": \"pmaps_%d.dds\",\n"
			//THE SLIDER IS BACK, BECAUSE THE TEXTURE IT REWRITES IS NOW THE RIGHT ONE.
			//
			//Content Manager writes the colour AND the flakes into the texture this entry
			//names. That used to be the paint's flat diffuse swatch, which is sampled with the
			//body's own uvs - one unit wrapped around the whole car - so CM's flakes came out
			//centimetres across. That was the "flakes look very strange" of 2026-09-17, and
			//turning the slider off was treating the symptom.
			//
			//Naming the group's DETAIL map instead is what every paint-shop car in the fleet
			//does, and that map is tiled 35 times across a panel, so CM's flakes land at the
			//size flakes are. Automation's MasterFlake is what the exporter bakes into it, and
			//the slider now adjusts that rather than fighting it.
			"        \"colorAvailable\": true,\n"
			"        \"flakesAvailable\": true,\n"
			"        \"defaultColor\": \"#%02X%02X%02X\",\n"
			"        \"enabled\": true\n"
			"    }",
			i == 0 ? "" : ",\n", label, groups[i].paintTexture.c_str(), groups[i].texture,
			groups[i].r, groups[i].g, groups[i].b);

		json += entry;
	}

	json += "\n]\n";

	const std::wstring path = m_ExportDirectory + L"\\ui\\cm_paintshop.json";

	std::ofstream out(path.c_str(), std::ios::binary);

	if (out.is_open())
	{
		out.write(json.c_str(), (std::streamsize)json.size());
		m_PaintShopEntries = (int)groups.size();
	}
}


//Content Manager's LOD generator, told what this car is made of.
//
//CM DOES NOT READ THIS FILE. It writes it.
//
//That was established the hard way, so it is worth writing down. The generator keeps its
//settings in CM's OWN storage - %LOCALAPPDATA%\AcTools Content Manager\Values.data holds a
//"Car LODs Generation" entry with the same UserDefinedValues and Stages shape inside it -
//and dumps that state into ui/cm_lods_generation.json after each run as a record. The 254
//installed cars carrying this file are records of what their authors had typed into the
//dialog, not inputs that configured it.
//
//The proof: a CockpitLr target of 9000 was written here - a value that is neither this
//exporter's 8000 nor CM's default 7000 - CM was fully restarted, the generator was run, and
//it used 7000 and then overwrote the file with 7000 and six nulls. Formatting was ruled out
//first by rewriting the file minified from CM's own output with only the values changed.
//
//So this is a REFERENCE, kept deliberately: the values below are the right answers for this
//car, ready to be pasted into the LOD generation dialog, which is the only way in. Two are
//worth the trouble every time:
//
//  Car paint       CM's default looks for shader:*_damage_dirt or texture:car_paint.dds and
//                  finds nothing here. Unset, "!$CarPaint" matches the whole car and LOD D
//                  comes out solid black.
//  LOD D removals  drop "materialBlendMode:alphaTest". The body's stamp cuts real holes so
//                  it stays alpha tested, while most fixtures no longer are - which is why
//                  LOD D currently keeps the trim and deletes the bodywork.
//
//What CM cannot work out on its own:
//
//  CAR_PAINT       its default looks for shader:*_damage_dirt or texture:car_paint.dds, and
//                  this exporter writes ksPerPixelMultiMap_AT against mat_N.dds, so it finds
//                  nothing. Paint that is not recognised gets distorted like any other panel
//                  and loses its material at LOD D.
//  STICKER_MESHES  decals and lettering, which CM nudges along their normal so they do not
//                  clip through the paint once the panel behind them has been simplified.
//  LESS_IMPORTANT  the generated floor and the suspension. The floor is never seen from a
//                  distance, and the arms hang off BODY here rather than off SUSP_xx, so CM's
//                  own $SuspensionMeshes rule cannot find them and would spend full detail
//                  on a wishbone.
//
//INTERIOR_MESHES stays null on purpose: COCKPIT_HR is set, and CM's own notes say that is the
//better way round.
void AuExpManager::WriteLodConfig()
{
	if (m_Model.materials.empty())
	{
		return;
	}

	//MESH names, not material names.
	//
	//This went out as material names first and CM answered "couldn't find any car paint
	//meshes". Its own lists are node names - $Brakes is "DISC_LF, DISC_RF, ..." - and the
	//honda fit's CAR_PAINT entry, "Honda_Fit_04, Honda_Fit_02, ...", turns out to be mesh
	//nodes in that car's kn5 and not materials at all. Anything that wants a material asks
	//for one by prefix, the way $Tyres says "shader:ksTyres".
	std::vector<std::string> paint, stickers, lessImportant;
	std::set<std::string> seen;

	auto add = [&seen](std::vector<std::string>& list, const std::string& name)
	{
		if (seen.insert(name).second)
		{
			list.push_back(name);
		}
	};

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		const std::string& n = m_Model.parts[i].name;
		const AuExpKn5::Material& m = m_Model.materials[m_Model.parts[i].material];

		//A two-sided panel is written twice and both copies want the same treatment
		const bool doubled = m.twoSided && !m.transparent;

		//shadeClass is set by the model writer as it chose each shader, so this is the same
		//decision rather than a second guess at it
		if (strcmp(m.shadeClass, "paint") == 0)
		{
			add(paint, n);

			if (doubled)
			{
				add(paint, n + "_BACK");
			}
		}
		else if (m.name.find("Text") != std::string::npos
			|| m.name.find("Badge") != std::string::npos
			|| m.name.find("Vinyl") != std::string::npos)
		{
			//Lettering and badges: alpha-tested planes sitting on the bodywork, which CM
			//nudges along their normal so they do not sink into a simplified panel
			add(stickers, n);

			if (doubled)
			{
				add(stickers, n + "_BACK");
			}
		}

		if (n.find("BODY_FLOOR") != std::string::npos || n.find("SUSP") != std::string::npos)
		{
			add(lessImportant, n);
		}
	}

	//The suspension arms are held in their own list, not in parts, so the loop above never
	//saw a single one - LESS_IMPORTANT went out naming nothing but the floor pan. CM's own
	//$SuspensionMeshes asks for the children of SUSP_xx and these hang off BODY, so unless
	//they are named here a wishbone keeps full detail at every distance.
	for (int c = 0; c < 4; c++)
	{
		for (size_t w = 0; w < m_Model.susp[c].size(); w++)
		{
			add(lessImportant, m_Model.susp[c][w].name);
		}
	}

	//CM reads these as comma separated lists
	auto join = [](const std::vector<std::string>& list)
	{
		std::string out;

		for (size_t i = 0; i < list.size(); i++)
		{
			if (i > 0)
			{
				out += ",";
			}

			//Names come from Automation's own libraries and from this exporter, so they are
			//plain identifiers - but a stray quote would break the file silently
			for (size_t c = 0; c < list[i].size(); c++)
			{
				const char ch = list[i][c];

				if (ch == '"' || ch == '\\')
				{
					out += '\\';
				}

				out += ch;
			}
		}

		return out;
	};

	auto field = [&join](const char* key, const std::vector<std::string>& list)
	{
		std::string out = "    \"";
		out += key;
		out += "\": ";

		if (list.empty())
		{
			out += "null";
		}
		else
		{
			out += "\"" + join(list) + "\"";
		}

		return out;
	};

	//One level of JSON escaping. Used twice over: once on the values inside a stage, and
	//then again on the finished stage, because CM stores each stage as a STRING holding
	//JSON rather than as a nested object.
	auto quote = [](const std::string& s)
	{
		std::string out = "\"";

		for (size_t i = 0; i < s.size(); i++)
		{
			const char ch = s[i];

			if (ch == '"' || ch == '\\')
			{
				out += '\\';
				out += ch;
			}
			else if (ch == '\n')
			{
				out += "\\n";
			}
			else
			{
				out += ch;
			}
		}

		out += "\"";
		return out;
	};

	//One LOD stage, in the shape CM saves them.
	//
	//Every field here is the string that the largest number of the 254 installed cars
	//carrying this file agree on - between 214 and 254 of them for each - so this is CM's
	//own template rather than anything invented. Only the triangle counts and the two
	//departures noted at the call site are chosen.
	//The three optional fields are passed explicitly rather than inferred, because the field
	//set genuinely differs by stage and matching it exactly leaves CM nothing to trip on:
	//no car's CockpitLr carries emptyNodesToKeep, and no car's LodD carries convertUv2.
	auto stage = [&quote](int triangles, const char* mergeExceptions, const char* mergeParents,
		const char* mergeAsBlack, const char* elementsToRemove,
		const char* elementsPriorities, const char* stickerOffset,
		bool wantEmptyNodes, bool wantConvertUv2, bool wantOffsets)
	{
		std::string s = "{\"isActive\":true,\"trianglesCount\":";

		s += std::to_string(triangles);

		//CM's own fix for exactly the thing that stops a simplifier: a mesh whose triangles
		//do not share vertices has no interior edges left to collapse
		s += ",\"applyWeldingFix\":true";

		s += ",\"mergeExceptions\":" + quote(mergeExceptions);
		s += ",\"mergeParents\":" + quote(mergeParents);
		s += ",\"mergeAsBlack\":" + quote(mergeAsBlack);
		s += ",\"elementsToRemove\":" + quote(elementsToRemove);

		if (wantEmptyNodes)
		{
			s += ",\"emptyNodesToKeep\":\"$ImportantNodes\"";
		}

		if (wantConvertUv2)
		{
			s += ",\"convertUv2\":\"$CarPaint\"";
		}

		s += ",\"elementsPriorities\":" + quote(elementsPriorities);

		if (wantOffsets)
		{
			s += ",\"offsetsAlongNormal\":" + quote(stickerOffset);
		}

		s += ",\"keepTemporaryFiles\":false}";
		return s;
	};

	std::string json;

	json += "{\n";
	json += "  \"UserDefinedValues\": {\n";
	//CAR_PAINT AS A TEXTURE RULE, NOT A LIST OF 118 NAMES.
	//
	//CM kept answering "couldn't find any car paint meshes" even once the list held nothing
	//but real mesh names - all 118 of them checked against the model and every one matched.
	//What the list also was, though, is 4,344 characters on a single line, where the stock
	//cars carry about a hundred. Whatever the reason it would not resolve, a rule is the
	//better thing to write.
	//
	//CM's own default for this field is "shader:*_damage_dirt, texture:car_paint.dds", so a
	//texture rule is the idiom, and this exporter happens to have exactly the right texture
	//to name: the model writer hands ac_maps_paint.dds to the paint shade class and to
	//nothing else - metal gets ac_maps_metal.dds and carbon ac_maps_carbon.dds. It picks out
	//122 meshes over 13 materials, which is the set the name list was describing.
	//
	//It also stops the file churning: the rule is one token whatever the car, where the list
	//was rebuilt out of fixture indices on every export.
	//BOTH FORMS, because CM's element language ORs on commas and only one of them has to
	//land. The rule is the one that ought to - it is CM's own idiom, and the model writer
	//gives ac_maps_paint.dds to the paint shade class and to nothing else - but whether
	//"texture:" looks at every slot or only the diffuse is not something CM's definitions
	//file settles, and ours sits in txMaps. The names are the fallback, and they cost
	//nothing now that merging has taken the list from 118 entries down to about 16.
	json += "    \"CAR_PAINT\": ";

	if (paint.empty())
	{
		json += "null";
	}
	else
	{
		json += "\"texture:car_paint.dds," + join(paint) + "\"";
	}

	json += ",\n";
	json += field("STICKER_MESHES", stickers) + ",\n";
	json += "    \"INTERIOR_MESHES\": null,\n";
	json += "    \"REMOVE_COMPLETELY\": null,\n";
	json += field("LESS_IMPORTANT", lessImportant) + ",\n";
	json += "    \"MORE_IMPORTANT\": null\n";
	json += "  },\n";

	//THE STAGES, which the first version of this file left out on the reasoning that they
	//are CM's business and that a copy here would go stale.
	//
	//That was wrong, and measurably so: all 254 installed cars that carry this file carry a
	//Stages block, and not one of them relies on the defaults. Leaving it out cost the car
	//every triangle target it should have had - LOD B came out at 105,780 triangles against
	//the 35,000 the rest of the field uses, and LOD C at 114,820, which is MORE than the LOD
	//above it.
	//
	//Two deliberate departures from the template, both for the same reason - it assumes a
	//Kunos car, where alpha testing means a grille or a decal rather than the whole body:
	//
	//  LOD D's removal list drops "materialBlendMode:alphaTest". On a car where 98% of the
	//  triangles are alpha tested that one line deletes everything, which is what turned LOD
	//  D into a single black slab - the generated floor pan, the one thing left standing.
	//
	//  REAR_AXLE and DAMAGE_GLASS_* come out of the merge lists because this exporter writes
	//  neither, and a name that matches nothing only makes the file harder to read.
	json += "  \"Stages\": {\n";

	json += "    \"CockpitLr\": " + quote(stage(8000,
		"$Lights\n$Mirrors",
		"COCKPIT_HR\nSTEER_HR",
		"",
		"$AnalogInstruments\n$BrokenGlass\n$ExtraRotating\n$LightAnimation\n"
		"$RemoveCompletely\n$TransparentMeshes\nCOCKPIT_LR\naabbSize<0.05",
		"$MoreImportantMeshes = 1.5\n$LessImportantMeshes = 0.5\nSTEER_HR = 1.5\n"
		"aabbRelMaxY<0.6 = 0.5",
		"", false, false, false)) + ",\n";

	json += "    \"LodB\": " + quote(stage(35000,
		"$Lights\n$Mirrors\n$GlowingBrakeDiscs",
		"$RimsAll\n$ExtraRotating\n$LightAnimation\n$Wheels\nCOCKPIT_HR",
		"",
		"$InteriorMeshes & ( $ExtraRotating, $LightAnimation, $Mirrors, $TransparentMeshes )\n"
		"$RemoveCompletely\nCOCKPIT_LR\naabbSize<0.05",
		"$LessImportantMeshes = 0.2\n$MoreImportantMeshes = 1.2\n$InteriorMeshes = 0.2\n"
		"$CarPaint, $Stickers = 1.2\n$Brakes = 0.2\n$SuspensionMeshes = 0.2",
		"$Stickers = 0.005", true, true, true)) + ",\n";

	json += "    \"LodC\": " + quote(stage(15000,
		"$Lights",
		"$LightAnimation\n$Wheels\nCOCKPIT_HR",
		"$BottomMeshes",
		"$AnalogInstruments\n$RimsBlurred\n$Brakes\n$BrokenGlass\n$ExtraRotating\n"
		"$InteriorExtras\n$RemoveCompletely\n$BrakesMeshes\n$SuspensionMeshes\n"
		"$InteriorMeshes & ( $ExtraRotating, $Lights, $LightAnimation, $Mirrors, "
		"$TransparentMeshes )\nCOCKPIT_LR\naabbSize<0.1\n*_BACK",
		"$LessImportantMeshes = 0.1\n$MoreImportantMeshes = 1.2\n$InteriorMeshes = 0.1\n"
		"$CarPaint, $Stickers = 1.2\n$BottomMeshes = 0.1",
		"$Stickers = 0.01", true, true, true)) + ",\n";

	json += "    \"LodD\": " + quote(stage(4000,
		"",
		"",
		" !$CarPaint, $InteriorMeshes ",
		"$AnalogInstruments\n$Brakes\n$BrakesMeshes\n$BrokenGlass\n$ExtraRotating\n"
		"$InteriorExtras\n$LicensePlate\n$RemoveCompletely\n$RimsBlurred\n"
		"$SuspensionMeshes\n$TransparentMeshes\nCOCKPIT_LR\nactive:no\n"
		"$InteriorMeshes & ( $ExtraRotating, $Lights, $LightAnimation, $Mirrors, "
		"aabbRelMaxY > 0.95 )\n$BottomMeshes\naabbSize<0.15\n*_BACK",
		"$LessImportantMeshes = 0.1\n$MoreImportantMeshes = 1.2\n$InteriorMeshes = 0.1\n"
		"$CarPaint, $Stickers = 1.2\n$Tyres = 0.5\n* = 0.2",
		"$Stickers = 0.02", true, false, true)) + "\n";

	json += "  }\n";
	json += "}\n";

	const std::wstring path = m_ExportDirectory + L"\\ui\\cm_lods_generation.json";

	std::ofstream out(path.c_str(), std::ios::binary);

	if (out.is_open())
	{
		out.write(json.c_str(), (std::streamsize)json.size());
		m_LodConfigPaint = (int)paint.size();
		m_LodConfigStickers = (int)stickers.size();
	}
}


//The ground shadows: body_shadow.png and one tyre_N_shadow.png a corner.
//
//840 of the 846 cars installed here ship these, so they are not optional dressing - they
//are how AC darkens the road under a car. The dynamic shadow map only handles the sun;
//this is the ambient occlusion, the part that says the car is blocking the sky, and
//without it the tarmac between the wheels renders as brightly as open road.
//
//What the format is, measured off the stock cars rather than guessed:
//
//  - body_shadow.png is 512x512, tyre shadows are 64x64
//  - the shadow lives in the RGB channels as grey; alpha is 255 throughout and unused
//  - the value is shadow DENSITY, so 0 is clear road and bright is dark ground
//  - the front of the car is at the TOP of the image
//
//That last one is worth saying how it was settled, because a car is nearly symmetric in
//plan and getting it backwards would never show. The F138 and the Exos 125 are not: both
//images have a full-width bar hard against the top edge, then a gap, then a narrow neck
//widening into a broad tail. That is a front wing, a nose and bodywork - so top is front.
//
//THE QUAD IS A FIXED WORLD SIZE, not the car's bounding box. This is the thing that is
//easy to get wrong and it is worth the space: fitting the silhouette to the texture makes
//every car cast the same enormous rectangle, because AC then stretches whatever it is
//given across a quad that does not change.
//
//Measured over 76 stock cars, by rasterising each one's own plan silhouette from its kn5
//and comparing it against the blob in that car's shipped body_shadow.png:
//
//    quad width   median 2.285 m   (range 1.81 - 3.03)
//    quad length  median 5.592 m   (range 4.78 - 6.44)
//    blob centre  u 0.499, v 0.492
//
//The cars in that sample run from a 2.99 m Abarth to a 5.50 m Ferrari, and the implied quad
//does not track their length at all - the Abarth fills 51% of its texture and the F138 89%,
//which is only possible if both were drawn at true scale into the same fixed canvas. The
//remaining spread is the artists' own drawing, not variation in the quad. The centre figures
//say it sits on the model origin.
//
//2.286 x 5.588 m happens to be exactly 90 x 220 inches, which is very likely where the
//numbers actually come from; the medians agree to within a tenth of a percent either way.
//
//The wheels are deliberately NOT drawn into the body shadow. On the F138 the blob is far
//narrower than the car's track, which is only possible if the tyre shadows cover the
//wheels - as their existence rather implies.
void AuExpManager::WriteShadowTextures()
{
	if (m_Model.parts.empty())
	{
		return;
	}

	//------------------------------------------------------------------ what to draw over
	//
	//THE QUAD IS THE CAR'S OWN, AND IT IS DECLARED IN data/ambient_shadows.ini.
	//
	//This was a hardcoded 2.286 x 5.588 for a long time, on the strength of measuring 76
	//stock cars and finding their implied quads clustered there. The cluster was real; the
	//conclusion was not. Those numbers are per-car DATA, and they live in
	//
	//    [SETTINGS]
	//    WIDTH=1.0        <- HALF extents, not full
	//    LENGTH=2.6
	//
	//which across 102 cars runs WIDTH 0.804 to 3.0 (median 1.0) and LENGTH 1.832 to 8.8
	//(median 2.8). Doubled, the medians are 2.0 x 5.6 m - which is why a median-of-the-fleet
	//constant looked so convincing.
	//
	//We never wrote the file, so AC fell back to 1 x 1 and every car this exporter has ever
	//produced cast a 2 x 2 m shadow regardless of its size. On a 5.6 m truck that is a small
	//square under the middle of the car, which is exactly what it looked like.
	//
	//So the quad is now the car's own plan size plus a margin, and the SAME numbers go into
	//the ini - the texture and the declared size have to agree or the shadow is stretched.
	//The margin keeps the silhouette off the border so its edges can stay soft, the way the
	//stock blobs do. Clamped to the range real cars actually use, so a bad measurement
	//cannot produce an absurd shadow.
	const float SHADOW_MARGIN = 1.12f;

	float quadX = 2.286f, quadZ = 5.588f;

	if (m_ModelMeasured && m_CarBounds.maxX > m_CarBounds.minX
		&& m_CarBounds.maxZ > m_CarBounds.minZ)
	{
		const float halfX = (m_CarBounds.maxX > -m_CarBounds.minX)
			? m_CarBounds.maxX : -m_CarBounds.minX;
		const float halfZ = (m_CarBounds.maxZ > -m_CarBounds.minZ)
			? m_CarBounds.maxZ : -m_CarBounds.minZ;

		quadX = halfX * 2.0f * SHADOW_MARGIN;
		quadZ = halfZ * 2.0f * SHADOW_MARGIN;
	}

	if (quadX < 1.608f) quadX = 1.608f;
	if (quadX > 6.0f)   quadX = 6.0f;
	if (quadZ < 3.664f) quadZ = 3.664f;
	if (quadZ > 17.6f)  quadZ = 17.6f;

	m_ShadowQuadX = quadX;
	m_ShadowQuadZ = quadZ;

	const float minX = -quadX * 0.5f, maxX = quadX * 0.5f;
	const float minZ = -quadZ * 0.5f, maxZ = quadZ * 0.5f;

	//------------------------------------------------------------------ silhouette
	const unsigned int SIZE = 512;
	const unsigned int SS = 2;                       //supersample, then average down
	const unsigned int RW = SIZE * SS;

	std::vector<unsigned char> cover((size_t)RW * RW, 0);

	const float spanX = maxX - minX, spanZ = maxZ - minZ;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		const AuExpKn5::MeshPart& part = m_Model.parts[i];

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			float tx[3], ty[3];

			for (int c = 0; c < 3; c++)
			{
				const AuExpKn5::Vertex& v = part.vertices[part.indices[t + c]];

				tx[c] = (v.px - minX) / spanX * (float)RW;
				ty[c] = (maxZ - v.pz) / spanZ * (float)RW;   //front at the top
			}

			int x0 = (int)floorf(tx[0] < tx[1] ? (tx[0] < tx[2] ? tx[0] : tx[2]) : (tx[1] < tx[2] ? tx[1] : tx[2]));
			int x1 = (int)ceilf(tx[0] > tx[1] ? (tx[0] > tx[2] ? tx[0] : tx[2]) : (tx[1] > tx[2] ? tx[1] : tx[2]));
			int y0 = (int)floorf(ty[0] < ty[1] ? (ty[0] < ty[2] ? ty[0] : ty[2]) : (ty[1] < ty[2] ? ty[1] : ty[2]));
			int y1 = (int)ceilf(ty[0] > ty[1] ? (ty[0] > ty[2] ? ty[0] : ty[2]) : (ty[1] > ty[2] ? ty[1] : ty[2]));

			if (x0 < 0) x0 = 0;
			if (y0 < 0) y0 = 0;
			if (x1 > (int)RW - 1) x1 = (int)RW - 1;
			if (y1 > (int)RW - 1) y1 = (int)RW - 1;

			const float area = (tx[1] - tx[0]) * (ty[2] - ty[0]) - (tx[2] - tx[0]) * (ty[1] - ty[0]);

			if (area > -0.0001f && area < 0.0001f)
			{
				continue;
			}

			const float inv = 1.0f / area;

			for (int y = y0; y <= y1; y++)
			{
				for (int x = x0; x <= x1; x++)
				{
					const float px = (float)x + 0.5f, py = (float)y + 0.5f;

					const float w0 = ((tx[1] - px) * (ty[2] - py) - (tx[2] - px) * (ty[1] - py)) * inv;
					const float w1 = ((tx[2] - px) * (ty[0] - py) - (tx[0] - px) * (ty[2] - py)) * inv;
					const float w2 = 1.0f - w0 - w1;

					if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f)
					{
						cover[(size_t)y * RW + x] = 255;
					}
				}
			}
		}
	}

	//------------------------------------------------------------------ down, then soften
	std::vector<unsigned char> shadow((size_t)SIZE * SIZE, 0);

	for (unsigned int y = 0; y < SIZE; y++)
	{
		for (unsigned int x = 0; x < SIZE; x++)
		{
			unsigned int sum = 0;

			for (unsigned int sy = 0; sy < SS; sy++)
			{
				for (unsigned int sx = 0; sx < SS; sx++)
				{
					sum += cover[(size_t)(y * SS + sy) * RW + x * SS + sx];
				}
			}

			shadow[(size_t)y * SIZE + x] = (unsigned char)(sum / (SS * SS));
		}
	}

	//Twice, because one box blur has a hard shoulder and two make a tent - which is what
	//the stock images look like along their edges.
	BlurGrey(shadow, SIZE, SIZE, 11);
	BlurGrey(shadow, SIZE, SIZE, 11);

	//190 is where the stock body shadows peak: the honda fit's tops out at 191 and the
	//audi r8's at 191. Full black would read as a hole in the road.
	for (size_t q = 0; q < shadow.size(); q++)
	{
		shadow[q] = (unsigned char)((unsigned int)shadow[q] * 190 / 255);
	}

	AuExpImage::SaveGreyPNG((m_ExportDirectory + L"\\body_shadow.png").c_str(),
		shadow.data(), SIZE, SIZE);

	//------------------------------------------------------------------ the four tyres
	//
	//Soft blobs with no tread or detail, as Kunos ship them - but sized to the tyre, because
	//these are drawn into a fixed quad the same way the body is. Their blobs run from 0.33
	//of the texture across on the abarth's skinny 165s to 0.70 on the F138's slicks, which
	//generic blobs could not do.
	//
	//Working back from the shipped images, the quad is about 0.50 x 0.90 m and the blob is
	//simply the wheel's plan footprint - its width by its diameter. The honda fit lands on
	//0.39 of 0.50, which is 0.195 m, its exact tyre width.
	const unsigned int TS = 64;

	const float TYRE_QUAD_X = 0.50f;
	const float TYRE_QUAD_Z = 0.90f;

	for (int corner = 0; corner < 4; corner++)
	{
		const bool front = corner < 2;

		const float width = front ? m_Geometry.tyreWidthFront : m_Geometry.tyreWidthRear;
		const float radius = front ? m_Geometry.wheelRadiusFront : m_Geometry.wheelRadiusRear;

		//Half the footprint over the whole quad. Falls back to the measured medians if
		//Automation never told us the tyre's size.
		float halfU = 0.20f, halfV = 0.35f;

		if (width > 0.05f && radius > 0.05f)
		{
			halfU = (width * 0.5f) / TYRE_QUAD_X;
			halfV = radius / TYRE_QUAD_Z;

			if (halfU > 0.45f) halfU = 0.45f;
			if (halfV > 0.45f) halfV = 0.45f;
		}

		std::vector<unsigned char> blob((size_t)TS * TS, 0);

		for (unsigned int y = 0; y < TS; y++)
		{
			for (unsigned int x = 0; x < TS; x++)
			{
				const float u = ((float)x + 0.5f) / (float)TS - 0.5f;
				const float v = ((float)y + 0.5f) / (float)TS - 0.5f;

				const float d = (u / halfU) * (u / halfU) + (v / halfV) * (v / halfV);

				blob[(size_t)y * TS + x] = d <= 1.0f ? 255 : 0;
			}
		}

		BlurGrey(blob, TS, TS, 4);
		BlurGrey(blob, TS, TS, 4);

		//A CAR WITH NO WHEELS CASTS NO WHEEL SHADOWS. Four faint ellipses were still being
		//laid on the road under a hovercar long after its wheels stopped being drawn - the
		//same empty-wheel-list question the model writer already answers, asked here too.
		//
		//The file is still WRITTEN, just empty. AC expects a tyre_N_shadow.png per corner
		//and what it does with a missing one is not worth finding out for no gain; a fully
		//transparent shadow costs two kilobytes and cannot surprise anybody.
		const bool wheelless = m_ExportWheels
			&& m_Model.wheels[0].empty() && m_Model.wheels[1].empty()
			&& m_Model.wheels[2].empty() && m_Model.wheels[3].empty();

		for (size_t q = 0; q < blob.size(); q++)
		{
			blob[q] = wheelless
				? 0
				: (unsigned char)((unsigned int)blob[q] * 150 / 255);
		}

		wchar_t name[64];
		swprintf_s(name, L"\\tyre_%d_shadow.png", corner);

		AuExpImage::SaveGreyPNG((m_ExportDirectory + name).c_str(), blob.data(), TS, TS);
	}
}




//A LAMP'S COLOUR IS ITS LENS'S, NEVER THE BULB'S BEHIND IT.
//
//Reported 2026-09-08: brake lights came out PINK and blown out. A brake cluster is several
//meshes and Automation gives each its own tint - the lens is red (243,0,28) and the bulb inside
//it is white (251,251,250). Both are on the brake channel, correctly, because both really are
//part of the brake light. But AC draws each mesh's emissive directly, with no notion that the
//lens is in front of the bulb, so a white mesh at brake intensity glows white and ADDS to the
//red beside it. Red plus white clips to pink, which is exactly what the car showed.
//
//In life the bulb is white and the lamp is red because you only ever see it THROUGH the lens.
//The fix is to say that once: within a lamp, the saturated tint is the lamp's colour.
//
//MEASURED ACROSS THE INSTALLED FLEET, 106 cars with a readable lights.ini: of 166 [BRAKE_n]
//sections, exactly ONE is near-neutral. Coloured brake lights are not a preference, they are
//what every car does. (Head lamps are the opposite - 320 of 736 [LIGHT_n] are near-white - which
//is why this correction is applied to the brake channel and not to that one.)
static bool LampTintIsNeutral(unsigned int tint)
{
	const int r = (int)((tint >> 16) & 0xFF);
	const int g = (int)((tint >> 8) & 0xFF);
	const int b = (int)(tint & 0xFF);

	const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	const int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);

	//Three quarters is the line the fleet survey used. A red lens sits far below it and a
	//white bulb far above, so nothing on a real car lands near the boundary.
	return hi <= 0 || lo * 4 >= hi * 3;
}


//How far from grey a tint is, 0 for neutral. Only ever compared, never published.
static int LampTintSaturation(unsigned int tint)
{
	const int r = (int)((tint >> 16) & 0xFF);
	const int g = (int)((tint >> 8) & 0xFF);
	const int b = (int)(tint & 0xFF);

	const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
	const int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);

	return hi - lo;
}


void AuExpManager::WriteExtConfig()
{
	struct Lamp
	{
		std::string mesh;
		float x, y, z;
		unsigned int tint;
	};

	std::vector<Lamp> heads, runnings, brakes, reverses, indicatorsL, indicatorsR;

	const float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		const int mi = m_Model.parts[p].material;

		if (mi < 0 || mi >= (int)m_Model.materials.size() || m_Model.parts[p].vertices.empty())
		{
			continue;
		}

		//AUTOMATION'S OWN CLASSIFICATION, same as lights.ini uses. This matched material NAMES
		//and got it wrong the same way: the Jemini's INDICATORS were being written into
		//EMISSIVE_REVERSE. The SDK names each lamp exactly, including WHICH SIDE an indicator
		//is on, so even the left/right split stops being a guess about position.
		const int lightType = m_Model.materials[mi].lightType;

		if (lightType < 0)
		{
			continue;
		}

		//A TAIL LIGHT IS NOT A BRAKE LIGHT, and this file disagreed with lights.ini about it.
		//
		//The two writers described the same car differently: here a TailLight went on the brake
		//channel, while WriteLightsIni put it with the head lights. So whether a tail lamp
		//burned with the switch or answered the pedal depended on which file the game happened
		//to be reading, which is not a decision either file should be making alone.
		//
		//lights.ini has it right. A tail lamp is the small red light that comes on with the
		//headlight switch and stays on; the brake light is the brighter one on the pedal. They
		//are often the same bulb at two intensities in reality, but they are two different
		//CHANNELS, and Automation already tells them apart.
		//
		//BUT ONLY A HEADLIGHT THROWS THE BEAM. These lamps are the CSP light SOURCES, not the
		//glowing meshes (lights.ini does those), and a tail lamp here joined the headlight group:
		//its red lens won the colour pick and its position dragged the beam's centre rearward, so
		//every car with tail lights lit the road red. Running lights stand in only when a car has
		//no headlight at all.
		const bool head = (lightType == AuCarExpLightType_HeadLight);
		const bool running = (lightType == AuCarExpLightType_Running);
		const bool brake = (lightType == AuCarExpLightType_BrakeLight);
		const bool reverse = (lightType == AuCarExpLightType_Reverse);
		//BOTH indicator types mean the same thing here - see the note where the side is
		//decided. The material carries one of them for lamps on both sides of the car, so
		//they cannot be told apart at this level and are not asked to be.
		const bool indicator = (lightType == AuCarExpLightType_IndicatorLeft)
			|| (lightType == AuCarExpLightType_IndicatorRight);

		if (!head && !running && !brake && !reverse && !indicator)
		{
			continue;
		}

		//Same guard as lights.ini: an interior fixture is not an exterior lamp, whatever
		//material it happens to wear
		if (m_Model.parts[p].name.find("EFT_INTERIOR") != std::string::npos)
		{
			continue;
		}

		Lamp lamp;
		lamp.mesh = m_Model.parts[p].name;
		lamp.tint = ((unsigned int)m_Model.materials[mi].r << 16)
			| ((unsigned int)m_Model.materials[mi].g << 8)
			| (unsigned int)m_Model.materials[mi].b;

		double sx = 0, sy = 0, sz = 0;

		for (size_t v = 0; v < m_Model.parts[p].vertices.size(); v++)
		{
			sx += m_Model.parts[p].vertices[v].px;
			sy += m_Model.parts[p].vertices[v].py;
			sz += m_Model.parts[p].vertices[v].pz;
		}

		const double n = (double)m_Model.parts[p].vertices.size();

		lamp.x = (float)(sx / n);
		lamp.y = (float)(sy / n) + lift;
		lamp.z = (float)(sz / n) + m_Geometry.bodyShiftZ;

		//NO POSITION TESTS. A lamp is what its material says it is, wherever it is mounted -
		//builders reuse housings across ends, and a tail light housing serving as a headlight
		//is common. The `z > 0` and `z < 0` guards here were rejecting exactly those.
		//
		//The side of an indicator is Automation's too: the SDK has IndicatorLeft and
		//IndicatorRight as separate types, so it does not have to be inferred from x either.
		if (head) heads.push_back(lamp);
		else if (running) runnings.push_back(lamp);
		else if (brake) brakes.push_back(lamp);
		else if (reverse) reverses.push_back(lamp);
		else if (indicator)
		{
			//WHICH SIDE IS THE ONE THING POSITION MUST DECIDE.
			//
			//The SDK has IndicatorLeft and IndicatorRight, and taking the side from them
			//looked like the obvious improvement over measuring x. It is not: the light type
			//belongs to the MATERIAL, and one indicator material is shared by the lamps on
			//BOTH sides of the car. A material cannot know where a mesh ended up. Every
			//indicator on a car came out as RIGHT, so the left signal had nothing at all.
			//
			//So the type says WHAT a lamp is, which is the part a material can answer, and
			//the mesh's own x says WHICH SIDE, which is the part only geometry can.
			if (lamp.x >= 0.0f)
			{
				indicatorsL.push_back(lamp);
			}
			else
			{
				indicatorsR.push_back(lamp);
			}
		}
	}

	if (heads.empty())
	{
		heads.swap(runnings);
	}

	//NOT JUST LAMPS ANY MORE. This bailed out whenever a car had no lights, which was fine
	//while the file held nothing else - and then the driver hide was added at the bottom of
	//this function and silently stopped being written for exactly those cars. The one that
	//reported it is a cube with no lamps at all, so it never got an ext_config.ini and the
	//driver stayed put through two rounds of fixing the wrong thing.
	//
	//AND NO GUARD AT ALL NOW. It then skipped the file for a car with no lamps and the Driver
	//box ticked - which also dropped the dash screen, the Android Auto head unit and acTweaker's
	//engine-sound block, all of which live further down, and left any older ext_config.ini on
	//disk with lamps the car no longer has. A guard that has to name every reason the file
	//exists has now failed twice; a file holding only its header costs nothing.

	//One light source per SIDE, not per mesh. A headlight cluster is several meshes, and a
	//separate CSP light for each stacks several overlapping beams on one corner of the car -
	//which is how a single blown-out patch on the ground appears instead of two even pools.
	struct Group
	{
		//`lens` picks the colour: true takes the most saturated mesh (a brake lamp is its red
		//lens), false the least (a headlight's beam is its bulb's - a tinted trim ring or
		//projector surround inside the cluster must not colour the road). A lamp whose every mesh
		//is yellow still comes out yellow either way.
		static void Sides(const std::vector<Lamp>& in, std::vector<Lamp>& out, bool lens)
		{
			for (int side = 0; side < 2; side++)
			{
				double sx = 0, sy = 0, sz = 0;
				unsigned int tint = 0xFFFFFF;
				int n = 0;

				for (size_t i = 0; i < in.size(); i++)
				{
					const bool left = in[i].x >= 0.0f;

					if ((side == 0) != left)
					{
						continue;
					}

					sx += in[i].x; sy += in[i].y; sz += in[i].z;

					//ONE CHOSEN MESH DECIDES THE COLOUR (see `lens`), not whichever happened to
					//come last - which is what this did, so a cluster's light was red or white
					//depending on mesh order. See LampTintIsNeutral for the brake case.
					const int sat = LampTintSaturation(in[i].tint);
					const int held = LampTintSaturation(tint);

					if (n == 0 || (lens ? sat > held : sat < held))
					{
						tint = in[i].tint;
					}

					n++;
				}

				if (!n)
				{
					continue;
				}

				Lamp lamp;
				lamp.x = (float)(sx / n);
				lamp.y = (float)(sy / n);
				lamp.z = (float)(sz / n);
				lamp.tint = tint;
				out.push_back(lamp);
			}
		}

		//A lens is tinted by the bulb behind it, so a near-neutral one is a white lamp
		static std::string Colour(unsigned int tint, float intensity)
		{
			const float r = (float)((tint >> 16) & 0xFF) / 255.0f;
			const float g = (float)((tint >> 8) & 0xFF) / 255.0f;
			const float b = (float)(tint & 0xFF) / 255.0f;

			const float hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
			const float scale = hi > 0.01f ? 1.0f / hi : 1.0f;

			char text[96];
			sprintf_s(text, "%.3f, %.3f, %.3f, %.1f", r * scale, g * scale, b * scale, intensity);

			return std::string(text);
		}
	};

	std::vector<Lamp> headSides, brakeSides, reverseSides;

	Group::Sides(heads, headSides, false);
	Group::Sides(brakes, brakeSides, true);
	Group::Sides(reverses, reverseSides, false);

	std::string ini;

	ini += "; Generated by the Automation Assetto Corsa exporter " ACEXPORTER_VERSION_STRING "\r\n";
	ini += "; Custom Shaders Patch only - stock AC ignores every section here.\r\n";
	ini += "; Lamps found by their Automation material; positions are mesh centres.\r\n\r\n";

	char buf[512];

	//HOW HARD A HEADLIGHT ACTUALLY BURNS, measured against 187 installed cars that ship a CSP
	//ext_config rather than picked. This was 20.0 per side, and these lamps are emitted one
	//per SIDE, so a car threw 40.0 in total:
	//
	//    headlight sources per car   median 1      p75 1      max 3
	//    TOTAL intensity per car     median 4.0    p75 10.0   p90 20.0
	//
	//Forty against a median of four. Ten times, and double the p90 - which is invisible on a
	//car by itself at dusk and blinding the moment there is a full grid of them at night,
	//which is exactly how it was reported.
	//
	//5.0 a side lands the car on 10.0 total, the fleet's p75: still a bright modern lamp,
	//four times dimmer than it was. RANGE is deliberately NOT touched - at 210 it is already
	//BELOW the stock median of 240, so reach was never the problem and changing two things at
	//once would make the next report unreadable.
	//
	//The brake lamps below were checked at the same time and are already right: 3.0 against a
	//stock median of 3.0, RANGE 4 against a p75 of 4. Left alone.
	const float HEADLIGHT_INTENSITY = 5.0f;

	for (size_t i = 0; i < headSides.size(); i++)
	{
		sprintf_s(buf,
			"[LIGHT_HEADLIGHT_%u]\r\nAFFECTS_TRACK=1\r\nCOLOR=%s\r\n"
			"POSITION=%.3f, %.3f, %.3f\r\nDIRECTION=0, -0.05, 1\r\n"
			"RANGE=210\r\nSPOT=120\r\nSPOT_SHARPNESS=0.4\r\n"
			"DIFFUSE_CONCENTRATION=0.88\r\nFADE_AT=450\r\nFADE_SMOOTH=50\r\n"
			"LOWBEAM_RANGE_MULT=5.0\r\nLOWBEAM_RANGE_MAX=130\r\n\r\n",
			(unsigned int)i, Group::Colour(headSides[i].tint, HEADLIGHT_INTENSITY).c_str(),
			headSides[i].x, headSides[i].y, headSides[i].z);

		ini += buf;
	}

	for (size_t i = 0; i < brakeSides.size(); i++)
	{
		sprintf_s(buf,
			"[LIGHT_BRAKE_%u]\r\nAFFECTS_TRACK=1\r\nCOLOR=%s\r\n"
			"POSITION=%.3f, %.3f, %.3f\r\nDIRECTION=0, 0, -1\r\n"
			"RANGE=4\r\nSPOT=155\r\nSPOT_SHARPNESS=0.4\r\nEXTERIOR_ONLY=1\r\n"
			"FADE_AT=120\r\nFADE_SMOOTH=30\r\n\r\n",
			(unsigned int)i, Group::Colour(brakeSides[i].tint, 3.0f).c_str(),
			brakeSides[i].x, brakeSides[i].y, brakeSides[i].z);

		ini += buf;
	}

	for (size_t i = 0; i < reverseSides.size(); i++)
	{
		sprintf_s(buf,
			"[LIGHT_REVERSE_%u]\r\nAFFECTS_TRACK=1\r\nCOLOR=1, 1, 1, 3\r\n"
			"POSITION=%.3f, %.3f, %.3f\r\nDIRECTION=0, -0.2, -1\r\n"
			"RANGE=8\r\nSPOT=140\r\nSPOT_SHARPNESS=0.4\r\nEXTERIOR_ONLY=1\r\n"
			"FADE_AT=120\r\nFADE_SMOOTH=30\r\n\r\n",
			(unsigned int)i, reverseSides[i].x, reverseSides[i].y, reverseSides[i].z);

		ini += buf;
	}

	//The emissive halves: which mesh lights up, and when. LOCATION tells CSP whether a turn
	//signal belongs to the front pair or the rear one.
	for (size_t i = 0; i < reverses.size(); i++)
	{
		ini += Format("[EMISSIVE_REVERSE_%u]\r\nNAME=%s\r\nCOLOR=%s\r\n\r\n",
			(unsigned int)i, reverses[i].mesh.c_str(),
			Group::Colour(reverses[i].tint, 8.0f).c_str());
	}

	for (int side = 0; side < 2; side++)
	{
		const std::vector<Lamp>& list = (side == 0) ? indicatorsL : indicatorsR;
		const char* which = (side == 0) ? "LEFT" : "RIGHT";

		for (size_t i = 0; i < list.size(); i++)
		{
			ini += Format(
				"[EMISSIVE_TURNSIGNAL_%s_%u]\r\nNAME=%s\r\nCOLOR=%s\r\n"
				"LAG=0.1\r\nSIMULATE_HEATING=0\r\nLOCATION=%s\r\n\r\n",
				which, (unsigned int)i, list[i].mesh.c_str(),
				Group::Colour(list[i].tint, 15.0f).c_str(),
				list[i].z > 0.0f ? "FRONT" : "BACK");
		}
	}

	//THE INSTRUMENT PANEL. This is the half vanilla AC cannot do: [DISPLAY_n] in
	//digital_instruments.ini only makes the mesh glow, so on its own the panel lights up
	//and stays blank. A scriptable display is what actually paints it, and it wants the
	//mesh, a canvas size and the script - all three settled when the panel was measured.
	//ONE BLOCK PER PANEL. A display paints the material of the meshes it names, so a car with
	//two instrument panels - two materials - needs two of them. They share the script and the
	//canvas size, because they draw the same layout; `...` is CSP's own way of asking for a
	//unique section name, so repeating it is how several blocks of one kind are written.
	if (m_ScreenW > 0 && m_ScreenH > 0)
	{
		for (size_t p = 0; p < m_ScreenPanels.size(); p++)
		{
			if (m_ScreenPanels[p].empty())
			{
				continue;
			}

			ini += Format(
				"[SCRIPTABLE_DISPLAY_...]\r\nACTIVE=1\r\nMESHES=%s\r\n"
				"RESOLUTION=%d,%d\r\nDISPLAY_POS=0,0\r\nDISPLAY_SIZE=%d,%d\r\n"
				"SKIP_FRAMES=0\r\nSCRIPT=dash.lua\r\n\r\n",
				m_ScreenPanels[p].c_str(), m_ScreenW, m_ScreenH, m_ScreenW, m_ScreenH);
		}
	}

	//RAIN DOES NOT FALL INSIDE THE CAR.
	//
	//Reported 2026-09-17 with a photograph: driving in rain, the wet paint look reaches parts of
	//the cabin it has no business on. CSP works out what is sheltered by baking a rain occlusion
	//map from the car - ours is there and healthy, 1.1 MB for the reported car against 267 KB for
	//the mx5 - but the interior of an Automation car is a set of fixtures sitting in an open shell
	//rather than a sealed cabin, so parts of it read as open sky.
	//
	//CSP takes an answer per car for exactly this. Its own configs for the Kunos cars use
	//[RAIN_FX_OCCLUSION_ADJUSTMENT_...] with MESHES or MATERIALS and a WETNESS bound - the abarth's
	//windscreen is adjusted the same way, for the same kind of reason.
	//
	//parent:COCKPIT_HR is the filter because that node IS the interior: the writer puts every mesh
	//named INTERIOR under it, and Content Manager's LOD generator already finds the cabin the same
	//way. A convertible would be kept dry too, which is wrong but a great deal less wrong than a
	//soaked dashboard under a roof.
	if (m_InteriorMeshes > 0)
	{
		ini += "[RAIN_FX_OCCLUSION_ADJUSTMENT_...]\r\nMESHES=parent:COCKPIT_HR\r\n"
			"WETNESS_MAX=0\r\n\r\n";
	}

	//THE WARNING LAMPS. A car script, because all it does is switch emissives: the symbols are
	//drawn into the model at export - see BuildTellTaleAtlas - after a scriptable display turned
	//out to be unable to draw an icon at all. CSP's icon set is not reachable from a display
	//script, and what reached the panel instead was the WORD "ATTENTION" in eight point type.
	if (m_TellTales.size() > m_TellTalesUnknown)
	{
		ini += "[SCRIPT_...]\r\nSCRIPT=telltales.lua\r\nSKIP_FRAMES=0\r\n\r\n";
	}

	//WHAT THE PARKING BRAKE MOVES - doors, on the bus this was written for.
	if (m_HandbrakeParts > 0)
	{
		ini += "[SCRIPT_...]\r\nSCRIPT=handbrake.lua\r\nSKIP_FRAMES=0\r\n\r\n";
	}

	//AND THE SUSPENSION SWINGING WITH ITS WHEELS - see SplitSuspensionForTravel
	if (m_SuspArmCorners > 0)
	{
		ini += "[SCRIPT_...]\r\nSCRIPT=suspension.lua\r\nSKIP_FRAMES=0\r\n\r\n";
	}

	//THE INFOTAINMENT SCREEN - CSP's own Android Auto, on the mesh SetupInfotainment prepared.
	//The mesh is looked up by its material here, after MergeParts, so the name is the one that
	//was actually written into the model.
	if (m_InfoW > 0 && m_InfoH > 0)
	{
		std::string infoMesh;

		for (size_t p = 0; p < m_Model.parts.size(); p++)
		{
			if (!m_Model.parts[p].vertices.empty()
				&& m_Model.materials[m_Model.parts[p].material].name == "AC_INFO_DISPLAY")
			{
				infoMesh = m_Model.parts[p].name;
				break;
			}
		}

		if (!infoMesh.empty())
		{
			//The reversing camera at the back of the car, a little over half its height up -
			//where a real one sits by the number plate. Left out if the car was never measured,
			//which only costs the rear-camera app.
			char camera[128] = "";

			if (m_CarBounds.maxZ - m_CarBounds.minZ > 1.0f)
			{
				sprintf_s(camera, "RearCameraPosition = 0, %.3f, %.3f\r\n",
					m_CarBounds.minY + 0.55f * (m_CarBounds.maxY - m_CarBounds.minY),
					m_CarBounds.minZ + m_Geometry.bodyShiftZ + 0.10f);
			}

			ini += Format(
				"; Android Auto head unit, CSP's own - on the fixture the car painted AC_INFO\r\n"
				"[INCLUDE: android_auto/config.ini]\r\n"
				"[Display_AndroidAuto]\r\n"
				"Meshes = %s\r\n"
				"Resolution = %d, %d\r\n"
				"Size = %d, %d\r\n"
				"Offset = 0, 0\r\n"
				"Scale = 1\r\n"
				"%s"
				"aftermarketComponent = 1\r\n\r\n",
				infoMesh.c_str(), m_InfoW, m_InfoH, m_InfoW, m_InfoH, camera);
		}
	}

	//THE DRIVER ON TRACK, WHICH IS A DIFFERENT QUESTION FROM THE SHOWROOM.
	//
	//Naming a driver model that does not exist removes the driver in the SHOWROOM
	//and not on TRACK - confirmed by the user after it was called solved on the
	//strength of a showroom render alone. On track something substitutes a driver
	//anyway, and on track it is CSP doing the drawing.
	//
	//So CSP is given its own list as well. This block was written once before and
	//then removed as "proven ineffective" - which it was not: the only export that
	//ever carried it was judged in the showroom, where the missing model had
	//already done the job and this could not have been seen to work or fail.
	//Deleting it on that evidence was wrong, and it is back on its own merits.
	//
	//NUMBERED FROM 100 on CSP's advice: these merge with the car's own driver3d.ini
	//entries, so low indices would collide.
	if (!m_ExportDriver)
	{
		static const char* const driverMeshes[] =
		{
			"DRIVER:HELMET_SUB1",
			"DRIVER:HELMET_SUB0",
			"DRIVER:HELMET_GLASS_SUB1",
			"DRIVER:HELMET_GLASS_SUB0",
			"DRIVER:HELMET_plastic",
			"DRIVER:GEO_Driver_FACE",
			"DRIVER:COLLARE_HANS",
			"DRIVER:Gloves",
			"DRIVER:suit",
		};

		for (int d = 0; d < (int)(sizeof(driverMeshes) / sizeof(driverMeshes[0])); d++)
		{
			sprintf_s(buf, "[DRIVER3D_HIDE_OBJECT_%d]\r\nNAME=%s\r\n\r\n",
				100 + d, driverMeshes[d]);

			ini += buf;
		}
	}

	//ANYTHING acTweaker PUT HERE IS CARRIED OVER.
	//
	//This file is rewritten from scratch on every export, and the generated engine sound
	//needs a [SCRIPT_...] block in it to run at all. So a re-export used to delete the block
	//while leaving the samples and the script beside it - and the symptom is not silence,
	//which would be obvious, but the DONOR's engine: with nothing to mute it, the borrowed
	//bank plays. The car sounds like a real car, just not like this one, and that is easy to
	//read as "the sound did not change".
	//
	//Only the region between acTweaker's own markers is carried, so nothing else about this
	//file survives an export - which is the point of regenerating it.
	{
		const std::string open = "; >>> acTweaker engine sound";
		const std::string close = "; <<< acTweaker engine sound";

		std::ifstream existing((m_ExportDirectory + L"\\extension\\ext_config.ini").c_str(),
			std::ios::binary);

		if (existing.is_open())
		{
			const std::string before((std::istreambuf_iterator<char>(existing)),
				std::istreambuf_iterator<char>());
			const size_t from = before.find(open);

			if (from != std::string::npos)
			{
				const size_t to = before.find(close, from);

				if (to != std::string::npos)
				{
					ini += "\r\n";
					ini += before.substr(from, to - from + close.size());
					ini += "\r\n";
					m_KeptSoundScript = true;
				}
			}
		}
	}

	WriteExportFile(L"extension/ext_config.ini", ini.c_str(), (int)ini.size());

	m_LightCounts[2] = (unsigned int)headSides.size();
	m_LightCounts[3] = (unsigned int)(indicatorsL.size() + indicatorsR.size());
	m_LightCounts[4] = (unsigned int)reverses.size();
}


void AuExpManager::WriteLightsIni()
{
	std::vector<std::string> brakes;
	std::vector<std::string> heads;
	std::vector<unsigned int> brakeTints;
	std::vector<unsigned int> headTints;


	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		const int mi = m_Model.parts[p].material;

		if (mi < 0 || mi >= (int)m_Model.materials.size())
		{
			continue;
		}

		const std::string& mn = m_Model.materials[mi].name;

		//A BULB IS A LAMP TOO, and it is the commonest one Automation ships.
		//
		//This matched only "Headlight" and "Brakelight", which threw away every
		//FixtureBulb_Light_* mesh - 55 of them across the exported fleet, the largest lamp
		//family there is. The damage was not subtle: one car came out with no headlights at
		//all, another with no lights whatsoever, and a truck carrying a roof light bar and
		//spot lamps lit 4 of its 32 headlight meshes.
		//
		//A bulb's name does not say which end of the car it is on, so its POSITION decides -
		//the same midZ the block below already computes to sanity-check the named ones.
		//AUTOMATION SAYS WHAT KIND OF LAMP THIS IS. Ask it.
		//
		//This used to match material NAMES - "Headlight", "Brakelight", "Bulb_Light" - and
		//then sort by position. Every part of that was unreliable. Lamp fixtures share a
		//generic Bulb_Light material, so indicators and fog lamps came through as brake
		//lights; and builders reuse housings freely, so a TAIL LIGHT HOUSING IS OFTEN USED
		//FOR A HEADLIGHT. Neither the name, the fixture type nor the position survives that.
		//
		//The SDK carries AuCarExpLightType per material and always did. These cars work in
		//BeamNG because Camshaft's own exporter reads it.
		const int lightType = m_Model.materials[mi].lightType;

		if (lightType < 0)
		{
			continue;
		}

		//AC's lights.ini has two channels. Head, tail and running lamps burn with the
		//headlight switch; only a brake light answers the pedal. Indicators and reversing
		//lamps have no vanilla channel at all, so they are left alone to emit whatever their
		//material does - which is what a parked car shows.
		bool isBrake = (lightType == AuCarExpLightType_BrakeLight);

		bool isHead = (lightType == AuCarExpLightType_HeadLight)
			|| (lightType == AuCarExpLightType_TailLight)
			|| (lightType == AuCarExpLightType_Running);

		if (!isBrake && !isHead)
		{
			continue;
		}

		//An INTERIOR fixture is never an exterior light, whatever material it wears.
		//
		//A material name says what a surface is MADE of, and is worth trusting for that. It
		//does not say where the surface ended up. Someone used a headlight material on an
		//interior fixture and it became a headlight shining out from behind the steering
		//wheel. The fixture TYPE is Automation's own classification, so this rejects the
		//case without guessing at shapes.
		if (m_Model.parts[p].name.find("EFT_INTERIOR") != std::string::npos)
		{
			continue;
		}

		//NO POSITION CHECK, AND NO FIXTURE-NAME OVERRIDE.
		//
		//Both used to live here and both were wrong. The position rule refused to believe a
		//head light behind the rear axle, and the fixture-name rule preferred a mesh called
		//EFT_TAILLIGHT over its material. Builders mount lamps wherever they like and reuse
		//housings across ends - a tail light housing doing duty as a headlight is common - so
		//neither the where nor the housing tells you what a lamp IS. The material does, and it
		//has already been asked above.
		//
		//TRIED AGAIN AND REJECTED AGAIN, 2026-09-08, this time with the measurement in hand.
		//The material light type IS junk - one bulb material reports HeadLight on four fixtures
		//and BrakeLight on five others - and Automation's real model is fixture[23] per SLOT,
		//falling back to the fixture TYPE. But a fixture is a CLUSTER and this code runs per
		//MESH: one EFT_TAILLIGHT holds both the tail lens and the brake bulb, so giving every
		//mesh in it the fixture's type collapses that distinction. Predicted against this car's
		//own 25 lamp meshes it moved ALL EIGHT BRAKE LIGHTS onto the head channel and left the
		//car with none. Whatever its faults, the material at least varies per mesh.
		//
		//So the fixture type cannot replace the material until fixture[23] is readable per
		//slot, which needs the Lua side. Do not re-attempt this half.

		const unsigned int tint = ((unsigned int)m_Model.materials[mi].r << 16)
			| ((unsigned int)m_Model.materials[mi].g << 8)
			| (unsigned int)m_Model.materials[mi].b;

		if (isBrake)
		{
			brakes.push_back(m_Model.parts[p].name);
			brakeTints.push_back(tint);
		}
		else
		{
			heads.push_back(m_Model.parts[p].name);
			headTints.push_back(tint);
		}
	}

	//A WHITE BULB ON THE BRAKE CHANNEL TAKES THE LENS'S COLOUR - see LampTintIsNeutral. Without
	//this the lens and the bulb both glow at brake intensity, one red and one white, and being
	//emissives on top of each other they add and clip to PINK. Only the brake channel is
	//corrected: a near-white head lamp is a normal headlight and 320 of the fleet's 736
	//[LIGHT_n] sections are exactly that.
	{
		unsigned int lens = 0;
		int best = 0;

		for (size_t i = 0; i < brakeTints.size(); i++)
		{
			const int sat = LampTintSaturation(brakeTints[i]);

			if (sat > best)
			{
				best = sat;
				lens = brakeTints[i];
			}
		}

		//Nothing to borrow from if the whole cluster is neutral - a car with only white brake
		//lamps is left exactly as Automation described it rather than being tinted a colour
		//nobody chose.
		if (!LampTintIsNeutral(lens))
		{
			for (size_t i = 0; i < brakeTints.size(); i++)
			{
				if (LampTintIsNeutral(brakeTints[i]))
				{
					brakeTints[i] = lens;
				}
			}
		}
	}

	if (brakes.empty() && heads.empty())
	{
		return;
	}

	std::string ini;

	ini += "; Generated by the Automation Assetto Corsa exporter " ACEXPORTER_VERSION_STRING "\r\n";
	ini += "; Meshes identified by their Automation material, not by shape.\r\n\r\n";
	ini += "[HEADER]\r\nVERSION=3\r\nFLASHING_BLINK_TIME=0.15\r\nFLASHING_REPEAT=8\r\n\r\n";

	//Scaled so the brightest channel reaches what the stock cars use. AC treats these as
	//emissive intensities rather than 0-255 colours, so a brake light really is 200 and a
	//headlight really is 70 - the tint only decides the hue.
	struct Emit
	{
		//THESE ARE EMISSIVE MULTIPLIERS, NOT A 0-255 COLOUR, and that is what made brake lights
		//come out PINK.
		//
		//The tint is scaled so its brightest channel reaches `peak` - 200 for a brake light.
		//Scaling every channel by the same factor turns a red lens (243,0,28) into 200,0,23,
		//which looks like red with a hint of blue and is not: at these magnitudes EVERY channel
		//above about 1.0 clips to full. 200 clips to full red and 23 clips to full BLUE, so the
		//lamp renders magenta. The hue the ratio was carrying never survives the clip.
		//
		//MEASURED ACROSS THE FLEET, 166 [BRAKE_n] sections in 106 cars: 106 of them are pure
		//single-channel - "200, 0, 0" - and the median off-channel share of the peak is 0.000,
		//with p90 at 0.070. Nobody writes a small off-channel here, because it cannot mean what
		//it looks like it means.
		//
		//So a channel that is only a small fraction of the peak is dropped outright. A quarter
		//is well clear of the fleet's p90 and well clear of a real two-colour lamp: amber
		//(255,165,0) keeps its green at 65% of peak, while the red lens's 12% blue goes.
		static std::string Colour(unsigned int tint, float peak)
		{
			const int r = (int)((tint >> 16) & 0xFF);
			const int g = (int)((tint >> 8) & 0xFF);
			const int b = (int)(tint & 0xFF);

			const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
			const float scale = hi > 0 ? peak / (float)hi : 0.0f;

			//A quarter of the peak. Below this the channel is lens tint or texture noise, and
			//multiplied up it becomes a second light of its own.
			const int floorAt = hi / 4;

			const float rOut = (r >= floorAt) ? r * scale : 0.0f;
			const float gOut = (g >= floorAt) ? g * scale : 0.0f;
			const float bOut = (b >= floorAt) ? b * scale : 0.0f;

			char text[96];
			sprintf_s(text, "%.0f,%.0f,%.0f", rOut, gOut, bOut);

			return std::string(text);
		}
	};

	for (size_t i = 0; i < brakes.size(); i++)
	{
		char head[64];
		sprintf_s(head, "[BRAKE_%u]\r\n", (unsigned int)i);

		ini += head;
		ini += "NAME=" + brakes[i] + "\r\n";
		ini += "COLOR=" + Emit::Colour(brakeTints[i], 200.0f) + "\r\n";
		ini += "OFF_COLOR=" + Emit::Colour(brakeTints[i], 20.0f) + "\r\n\r\n";
	}

	for (size_t i = 0; i < heads.size(); i++)
	{
		char head[64];
		sprintf_s(head, "[LIGHT_%u]\r\n", (unsigned int)i);

		ini += head;
		ini += "NAME=" + heads[i] + "\r\n";
		ini += "COLOR=" + Emit::Colour(headTints[i], 70.0f) + "\r\n\r\n";
	}

	WriteExportFile(L"data/lights.ini", ini.c_str(), (int)ini.size());

	m_LightCounts[0] = (unsigned int)brakes.size();
	m_LightCounts[1] = (unsigned int)heads.size();
}


//HOW BIG THE GROUND SHADOW IS DRAWN. Without this AC uses 1 x 1, which is a 2 m square.
//WIDTH and LENGTH are HALF extents - see the note in WriteShadowTextures for where that
//comes from - so they are half the quad the texture was rasterised into. The two must
//agree: the texture carries the shape, this carries the scale.
//HOW FAR THE REAR SITS ABOVE THE FRONT, in metres. Two contributions, and both belong in the
//body's ANGLE rather than in the hub heights:
//
//  the ADVANCED TRIM sliders, scaled and handed over by the Lua - which owns that constant so
//  that suspensions.ini and this cannot drift apart;
//
//  and the TYRES, because Automation's hubs are level relative to the body, so different sized
//  tyres at the two ends tilt the car on their own. The exporter used to express this by
//  putting the two HUBS at different heights and holding the body level - the same car
//  described the wrong way round, and why the rear wheel sat out of its arch.
float AuExpManager::RakeHeight() const
{
	return m_RakeSliderHeight + TyreRakeHeight();
}


//THE TYRES' SHARE OF THE RAKE: how much higher the ground under the front tyre sits than the
//ground under the rear one, in the body's own frame. That is the tilt the body needs for both to
//touch a flat road.
//
//IT USED TO BE THE RADIUS DIFFERENCE, on the truck's evidence that Automation hands its hubs over
//level whatever the tyres. That is not always so. Reported 2026-12-17 on a car with rear tyres
//9.75 cm bigger in radius: its rear hubs came over 9.74 cm HIGHER, so both tyres already met the
//same ground with the body level - and the exporter added the 9.75 cm again as 2.1 degrees of
//nose-down, burying the rear wheels in the body. A second car from the same builder did the
//same. The R271 (15 mm bigger rear tyres, hubs 3 mm apart) and the truck are the level-hub case,
//and the ground difference gives them what the radius difference did.
//
//Only when the tyres really differ. On matched tyres the hubs disagree by 2 to 7 mm on most cars
//- noise the old rule ignored, on cars confirmed level in game - so those keep a share of zero.
float AuExpManager::TyreRakeHeight() const
{
	const float front = m_Geometry.wheelRadiusFront, rear = m_Geometry.wheelRadiusRear;

	if (!(rear > 0.10f && front > 0.10f) || fabsf(rear - front) < 0.005f)
	{
		return 0.0f;
	}

	if (m_WheelMatrixKnown[0] && m_WheelMatrixKnown[1]
		&& m_TyreMatrix[0][1] != 0.0f && m_TyreMatrix[1][1] != 0.0f)
	{
		return (m_TyreMatrix[0][1] - front) - (m_TyreMatrix[1][1] - rear);
	}

	return rear - front;
}


//THE CAR'S ATTITUDE. Automation calls it rake; it is nose-down on most cars that have any.
//
//NOTHING IN THE EXPORTED GEOMETRY CARRIES IT. Measured on a truck that is visibly nose-down,
//Automation's two hubs come over at y 0.380493 and 0.379087 - 1.4 mm apart over a 3.371 m
//wheelbase, which is 0.024 degrees and nothing - and the body mesh is level to within 3 mm
//along its whole floor. Automation applies the attitude when it DRAWS the car.
//
//It survives in two places, and both belong in the body's angle rather than anywhere else:
//
//  THE TYRES. Automation's hubs are level RELATIVE TO THE BODY, so if the two axles carry
//  different sized tyres the body must tilt for both to touch flat ground. That truck's rear
//  tyre is 45 mm bigger, which is 0.79 degrees. The exporter used to express this by putting
//  the two HUBS at different heights and holding the body level, which is the same car
//  described the wrong way round - and it is why the rear wheel sat out of its arch.
//
//  ADVANCED TRIM. FrontRideHeight and RearRideHeight, editor sliders that Camshaft's own
//  dialog warns can break the BeamNG exporter - which is exactly what we measured. Eight of
//  eleven cars here have them equal; this truck reads front 8, rear 16.
//
//AND NOT GRAPHICS_PITCH_ROTATION, WHICH WAS TRIED AND DOES NOTHING.
//
//car.ini has a key that looks made for exactly this, and 107 of 108 stock cars set it - so it
//is the obvious thing to reach for instead of turning a million vertices. It was tested on an
//installed car at 20 degrees, which next to the fleet's entire range of -1.0 to +1.0 should
//have stood the truck on its nose. The showroom did not move at all.
//
//Whatever it does, it is not a body attitude the showroom draws, so it cannot replace this.
//Do not spend another round on it without first reproducing that test.
//
//WHY THE BODY AND NOT BASEY. BASEY is a physics number. In the sim AC solves the suspension
//and the body settles, so rake appears - but the showroom has no solver: it draws the body
//where the model puts it and hangs the wheels underneath. Raking with BASEY alone moves the
//WHEELS in the showroom and leaves the car level. The attitude has to be in the mesh, and
//suspensions.ini then has to be made to settle to the SAME angle or the two views disagree.
void AuExpManager::RakeBody()
{
	const float height = RakeHeight();

	if (!(fabsf(height) > 0.001f) || m_Geometry.wheelbase < 0.5f)
	{
		return;
	}

	const float angle = atan2f(height, m_Geometry.wheelbase);

	//Sanity: no car is raked more than a few degrees, and a bad slider should not be able to
	//stand the model on its nose.
	if (fabsf(angle) > 0.14f)
	{
		return;
	}

	const float c = cosf(angle), s = sinf(angle);

	//Turned about the WHEELBASE MIDPOINT AT ROAD LEVEL, so neither end is displaced on its
	//own and the tyres stay where they were put.
	const float pivotZ = (m_TyreMatrix[0][2] + m_TyreMatrix[1][2]) * 0.5f
		- m_BodyOffsetZ * 0.01f;
	const float pivotY = m_Geometry.groundKnown ? m_Geometry.groundY : 0.0f;

	for (size_t p = 0; p < m_Model.parts.size(); p++)
	{
		AuExpKn5::MeshPart& part = m_Model.parts[p];

		for (size_t v = 0; v < part.vertices.size(); v++)
		{
			AuExpKn5::Vertex& vert = part.vertices[v];

			const float y = vert.py - pivotY;
			const float z = vert.pz - pivotZ;

			vert.py = y * c - z * s + pivotY;
			vert.pz = y * s + z * c + pivotZ;

			//The normals turn too, or the lighting belongs to the old attitude
			const float ny = vert.ny, nz = vert.nz;

			vert.ny = ny * c - nz * s;
			vert.nz = ny * s + nz * c;
		}
	}

	//THE EXHAUST TIPS TURN WITH THE BODY, or the flames stay where the pipes used to be.
	//
	//Tips are measured off the exhaust meshes as they ARRIVE, during the export callbacks, long
	//before this runs - and nothing moved them afterwards. The exhaust mesh itself is one of the
	//parts above and did turn, so on a raked car the pipe went one way and its flame stayed put.
	//WriteFlamesIni runs after this, so turning the stored tips here is enough. Lamps never had
	//the problem: their positions are taken from the parts, after the turn.
	//
	//THE SIZE OF IT, on the cars exported so far: six are raked. The truck is 2.67 degrees with
	//its tailpipe about 2 m behind the pivot, so its pipe moved roughly 9 cm upward and its flame
	//did not. The other five are 0.3 to 0.5 degrees - about a centimetre.
	//
	//Each tip is moved by the displacement of its box's centre and keeps its size, which is the
	//pipe's own: the flame is scaled off that width. A rotation this small shifts the far edge of
	//a pipe-sized box by under 5 mm against its centre, so the box does not need re-bounding.
	//The pipe's direction turns exactly as a normal does.
	auto turnTip = [c, s](AeroDevice& tip, float aroundY, float aroundZ)
	{
		const float y = (tip.minY + tip.maxY) * 0.5f - aroundY;
		const float z = (tip.minZ + tip.maxZ) * 0.5f - aroundZ;

		const float dy = (y * c - z * s) - y;
		const float dz = (y * s + z * c) - z;

		tip.minY += dy;
		tip.maxY += dy;
		tip.minZ += dz;
		tip.maxZ += dz;

		const float dirY = tip.dirY, dirZ = tip.dirZ;

		tip.dirY = dirY * c - dirZ * s;
		tip.dirZ = dirY * s + dirZ * c;
	};

	//Tips taken from exhaust MESHES are in the vertices' space, so they turn about the same pivot.
	for (size_t i = 0; i < m_ExhaustTips.size(); i++)
	{
		turnTip(m_ExhaustTips[i], pivotY, pivotZ);
	}

	//TIPS TAKEN FROM THE EXHAUST PATH ARE NOT. See WriteFlamesIni: path points arrive in the wheel
	//matrices' space, about 30 cm vertically from the vertices', so the same physical pivot has
	//to be written in theirs - road level under the hubs, at the matrices' own wheelbase midpoint.
	//Turning them about the vertex pivot would put the error of that 30 cm gap into every flame
	//on a car whose flames came from the path.
	if (!m_ExhaustPathTips.empty())
	{
		float roadSum = 0.0f;
		int roadCount = 0;

		for (int axle = 0; axle < 2; axle++)
		{
			const float radius = axle == 0 ? m_Geometry.wheelRadiusFront : m_Geometry.wheelRadiusRear;

			if (m_WheelMatrixKnown[axle] && radius > 0.05f)
			{
				roadSum += m_TyreMatrix[axle][1] - radius;
				roadCount++;
			}
		}

		const float pathPivotY = roadCount > 0 ? roadSum / (float)roadCount : pivotY;
		const float pathPivotZ = (m_TyreMatrix[0][2] + m_TyreMatrix[1][2]) * 0.5f;

		for (size_t i = 0; i < m_ExhaustPathTips.size(); i++)
		{
			turnTip(m_ExhaustPathTips[i], pathPivotY, pathPivotZ);
		}
	}

	m_RakeApplied = angle;
}


void AuExpManager::WriteAmbientShadowsIni()
{
	if (!(m_ShadowQuadX > 0.0f) || !(m_ShadowQuadZ > 0.0f))
	{
		return;
	}

	//BINARY: the text below already carries \r\n, and a text-mode stream turned each into \r\r\n
	std::ofstream file((m_ExportDirectory + L"\\data\\ambient_shadows.ini").c_str(), std::ios::binary);

	if (!file)
	{
		return;
	}

	NoteWritten(L"data/ambient_shadows.ini");

	char body[128];

	sprintf_s(body, "[SETTINGS]\r\nWIDTH=%.4f\r\nLENGTH=%.4f\r\n",
		m_ShadowQuadX * 0.5f, m_ShadowQuadZ * 0.5f);

	file << body;
}


void AuExpManager::WriteCollidersIni()
{
	if (!m_Geometry.IsValid() || !m_CarBounds.IsValid())
	{
		return;
	}

	//THE FLOOR PAN, NOT THE LOWEST THING BOLTED TO THE CAR.
	//
	//Reported 2026-09-05 on the AVG MS5: the car grounded out and rode on its collider. This
	//expression read m_CarBounds.minY, and m_CarBounds comes from the PREVIEW CAMERA's box -
	//the whole model, fixtures included. A mudflap hangs below the floor pan, so minY was the
	//bottom of a mudflap and COLLIDER_0 went there. The 0.02..0.5 guard passed happily,
	//because a mudflap is still a plausible-looking floor height.
	//
	//The BODY parts come from AddBodyMesh, the SDK's shell without fixtures, so their lowest
	//point is the floor pan itself. A splitter or a side skirt still collides - those are
	//bodywork. A mudflap does not, and should not: it is flexible, and AC models nothing of
	//that.
	float shellFloor = 0.0f;
	bool shellKnown = false;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		if (m_Model.parts[i].name.compare(0, 4, "BODY") != 0)
		{
			continue;
		}

		for (size_t v = 0; v < m_Model.parts[i].vertices.size(); v++)
		{
			const float y = m_Model.parts[i].vertices[v].py;

			if (!shellKnown || y < shellFloor)
			{
				shellFloor = y;
				shellKnown = true;
			}
		}
	}

	//AND THE SAME OVER EVERYTHING, so the two can be compared. The gap between them IS the
	//mudflap: the shell is the floor pan, this is the lowest thing bolted to the car. Reported
	//rather than acted on - a splitter and a mudflap both show up here and only one of them
	//should hold the car off the ground, and nothing yet measured tells them apart.
	float partsFloor = 0.0f;
	bool partsKnown = false;

	for (size_t i = 0; i < m_Model.parts.size(); i++)
	{
		for (size_t v = 0; v < m_Model.parts[i].vertices.size(); v++)
		{
			const float y = m_Model.parts[i].vertices[v].py;

			if (!partsKnown || y < partsFloor)
			{
				partsFloor = y;
				partsKnown = true;
			}
		}
	}

	//INTO AC'S SPACE BEFORE ANYTHING JUDGES THEM. The parts are in the BODY's space; cgHeight
	//and the sanity band below are both measured FROM THE ROAD.
	//
	//This is the same mistake the collision shell made, caught here by its symptom: the body
	//floor measured 0.000433, the band wanted 0.02 to 0.5, so it FAILED and COLLIDER_0 quietly
	//fell back to the old fixture-contaminated reading - on the very car this was meant to fix.
	//In AC's space that floor is 0.187, which passes comfortably.
	const float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

	if (shellKnown)
	{
		shellFloor += lift;
	}

	if (partsKnown)
	{
		partsFloor += lift;
	}

	m_FloorShell = shellKnown ? shellFloor : 0.0f;
	m_FloorParts = partsKnown ? partsFloor : 0.0f;
	m_FloorShellKnown = shellKnown;

	//Same sanity band as before, applied to the better measurement. A car with no body mesh
	//at all - and the user reports those exist, built entirely from fixtures - has no floor
	//pan to read, so it falls back to the old reading rather than to nothing.
	const float floor = (shellKnown && shellFloor > 0.02f && shellFloor < 0.5f)
		? shellFloor
		: ((m_CarBounds.minY > 0.02f && m_CarBounds.minY < 0.5f)
			? m_CarBounds.minY
			: m_Geometry.rideHeight);

	if (!(floor > 0.0f) || !(m_Geometry.cgHeight > 0.0f))
	{
		return;
	}

	const float height = 0.10f;

	//Sized off the stock cars rather than off a rule of thumb. Across 100 of them the
	//underside box runs 0.99 of the front track wide and 1.27 of the wheelbase long, so a
	//first version at track minus 0.30 and exactly the wheelbase came out 0.73 and 1.00 -
	//visibly smaller than the car in Content Manager, which is how this was spotted.
	//Off the MEASURED planes. Sized off Automation's reported track this came out about
	//15 cm narrower than the car on the GT3 - 1.38 against a front plane of 1.535 - so the
	//car collided appreciably narrower than it looked.
	const float frontTrack = HalfTrack(0) * 2.0f;
	const float rearTrack = HalfTrack(1) * 2.0f;

	//A SINGLE-WHEEL AXLE IS NOT A TRACK, and taking it as one collapses this box.
	//
	//Reported after the three-wheeler work: the floor collider came out 0.6 m wide under a
	//1.6 m car, so it rolled onto its side and the bodywork clipped through the road. The
	//Vierwiel's rear "track" is 0.028 m - two coincident wheels - so it won the narrowest
	//test, the width came out at 0.027, and only the 0.6 m minimum stopped it vanishing
	//altogether.
	//
	//The underside box is about how wide the CAR is, not how far apart one axle's wheels are.
	//A centreline axle says nothing about that, so it is skipped and the other axle decides.
	bool haveTrack = false;
	float narrowestTrack = 0.0f;

	for (int axle = 0; axle < 2; axle++)
	{
		if (m_SingleWheelAxle[axle])
		{
			continue;
		}

		const float track = axle == 0 ? frontTrack : rearTrack;

		if (!haveTrack || track < narrowestTrack)
		{
			narrowestTrack = track;
			haveTrack = true;
		}
	}

	//Both axles central is not a car this exporter has seen, but a fallback beats a zero:
	//the body's own width is what the box is standing in for anyway.
	if (!haveTrack)
	{
		narrowestTrack = (m_ModelMinX < m_ModelMaxX) ? (m_ModelMaxX - m_ModelMinX) : 0.0f;
	}

	float width = narrowestTrack * 0.95f;

	if (width < 0.6f)
	{
		width = 0.6f;
	}

	//Long enough to ground out at the ends, which is what actually happens over a kerb.
	//Measured body length where we have it, so the overhangs count.
	const float bodyLength = m_ModelMeasured ? (m_ModelMaxZ - m_ModelMinZ) : 0.0f;

	float length = (bodyLength > m_Geometry.wheelbase) ? bodyLength * 0.80f : m_Geometry.wheelbase;

	if (length < m_Geometry.wheelbase)
	{
		length = m_Geometry.wheelbase;
	}

	//Everything in this file is relative to the centre of gravity, which sits cgHeight off
	//the road, so the box centre is that far below it plus its own half height.
	const float centreY = (floor + height * 0.5f) - m_Geometry.cgHeight;

	//The model origin is the wheelbase midpoint, which sits this far forward of the CG
	const float originToCG = (m_Geometry.axleFront + m_Geometry.axleRear) * 0.5f;

	//Centred on the BODY now that the box spans it, rather than on the axle midpoint
	const float bodyCentreZ = m_ModelMeasured ? (m_ModelMinZ + m_ModelMaxZ) * 0.5f : 0.0f;

	const float centreZ = bodyCentreZ + originToCG + m_Geometry.bodyShiftZ;

	std::ofstream file((m_ExportDirectory + L"\\data\\colliders.ini").c_str());

	if (!file.is_open())
	{
		return;
	}

	NoteWritten(L"data/colliders.ini");

	file << "; Generated by the Automation Assetto Corsa exporter " ACEXPORTER_VERSION_STRING "\n";
	file << "; One box from axle to axle, for the underside against kerbs and asphalt.\n";
	file << "; Everything is relative to the centre of gravity.\n\n";
	file << "[COLLIDER_0]\n";
	file << "CENTRE=0.0000, " << centreY << ", " << centreZ << "\n";
	file << "SIZE=" << width << ", " << height << ", " << length << "\n";
	file << "GROUND_ENABLE=1\n";
	file.close();
}

//One fixture mesh. Named after the fixture it belongs to so the kn5 nodes stay readable,
//and counted so the report can show how many actually arrived.
void AuExpManager::CaptureFixture(const AuCarExpMesh* mesh, const wchar_t* name,
	const float* matrixOverride)
{
	if (!mesh)
	{
		return;
	}

	std::string label = name ? ToUtf8(std::wstring(name)) : std::string();

	//kn5 node names are plain bytes; keep them tame so nothing downstream has to guess
	for (size_t i = 0; i < label.size(); i++)
	{
		const char c = label[i];
		const bool safe = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')
			|| (c >= '0' && c <= '9') || c == '_';

		if (!safe)
		{
			label[i] = '_';
		}
	}

	if (label.empty())
	{
		label = "FIXTURE";
	}

	char prefix[96];
	sprintf_s(prefix, "FX_%.80s_%u", label.c_str(), m_FixtureCount);

	m_FixtureCount++;

	PendingFixture pending;
	pending.label = label;
	pending.firstPart = m_Model.parts.size();

	//The same number the prefix just used, which is what the mesh names carry.
	pending.meshIndex = (int)(m_FixtureCount - 1);

	{
		const AuCarExpVector lo = mesh->GetMin();
		const AuCarExpVector hi = mesh->GetMax();

		//Automation works in centimetres, which is what the fixture list is in too.
		const float dx = hi.x - lo.x;
		const float dy = hi.y - lo.y;
		const float dz = hi.z - lo.z;

		pending.reach = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
	}

	memcpy(pending.matrix, matrixOverride ? matrixOverride : mesh->GetTransform(),
		sizeof(pending.matrix));

	//Keep one raw matrix per kind of fixture for the report
	if (m_FixtureMatrixSample.find(label) == m_FixtureMatrixSample.end())
	{
		m_FixtureMatrixSample[label] = std::vector<float>(pending.matrix, pending.matrix + 16);
	}

	//A fixture's own frame has its X the other way round from the frame the vertices and
	//the translation arrive in, so the rotation has to be conjugated by an X flip before
	//it is applied: F * M * F, which negates exactly these four off-diagonal terms and
	//leaves the diagonal and the translation alone.
	//
	//This was derived from which fixtures came out wrong rather than guessed. Conjugating
	//by an X flip has a signature no other correction has - a rotation about X survives it
	//untouched, while a rotation about Y is inverted - and that is exactly what the car
	//showed: the wing and the aerial (both rotated about the lateral axis) were right,
	//while the mirror, fuel cap, handle, vent and interior (all rotated about the vertical
	//axis) were wrong.
	//
	//It also explains why nothing else moved. A conjugation is not a mirror of the car: it
	//shifts no positions, so the body and the wheels stay put and only orientations change.
	//Testing for a global X mirror separately ruled that out - Kunos puts WHEEL_LF at
	//positive X on the Miata, AE86 and Abarth, which is what we already do.
	//
	//Fixtures whose off-diagonal terms are zero - the wing, aerial, bumper bar, number
	//plate, lip, exhaust, tail light - are untouched by this, which is why they were
	//already correct.
	pending.matrix[1] = -pending.matrix[1];
	pending.matrix[2] = -pending.matrix[2];
	pending.matrix[4] = -pending.matrix[4];
	pending.matrix[8] = -pending.matrix[8];

	//And the mesh's own bounds BEFORE anything is done to it. GetMin/GetMax are local -
	//the tyre proved that, arriving at -0.3075..+0.3075 on a 0.615 diameter - so this is
	//the fixture exactly as Automation authored it.
	//
	//The size it arrives at against the size it ends up is what says whether Automation
	//conformed it before export. A fixture that turns up already the size it should be on
	//the car has been shaped already, and re-applying its matrix is then wrong.
	{
		const float SCALE = 0.01f;

		const AuCarExpVector rawMin = mesh->GetMin();
		const AuCarExpVector rawMax = mesh->GetMax();

		FixtureBounds& raw = m_FixtureBounds[label];

		if (!raw.rawAny)
		{
			raw.rawMinX = rawMin.x * SCALE; raw.rawMaxX = rawMax.x * SCALE;
			raw.rawMinY = rawMin.y * SCALE; raw.rawMaxY = rawMax.y * SCALE;
			raw.rawMinZ = rawMin.z * SCALE; raw.rawMaxZ = rawMax.z * SCALE;
			raw.rawAny = true;
		}
	}

	//Captured in the fixture's OWN space. PlaceFixtures puts it on the car once the body
	//is complete, because which way round the matrix reads is decided by fitting to it.
	CaptureMesh(mesh, prefix);

	pending.endPart = m_Model.parts.size();

	if (pending.endPart > pending.firstPart)
	{
		//THE FIXTURE'S OWN ORIGIN, onto every part it produced. Recorded here because this is
		//the only place the transform and the parts are both in hand - the vertices are baked
		//into body space immediately after, and the mount point cannot be recovered from them.
		//Centimetres, like every other matrix read in this file.
		for (size_t p = pending.firstPart; p < pending.endPart && p < m_Model.parts.size(); p++)
		{
			m_Model.parts[p].originX = pending.matrix[12] * 0.01f;
			m_Model.parts[p].originY = pending.matrix[13] * 0.01f;
			m_Model.parts[p].originZ = pending.matrix[14] * 0.01f;
			m_Model.parts[p].originKnown = true;
		}

		m_PendingFixtures.push_back(pending);
	}
}

//One of the meshes that sits behind a checkbox - engine, exhaust, chassis.
//
//These go through exactly the same route as a fixture, and for the same reason: like a
//fixture and unlike the body, each is modelled about its own origin and carries its own
//transform, so it has to be placed and then rebased by the body's matrix. Sharing the
//path means the X-conjugation is applied in one place only, and any future correction to
//it lands on all of them at once.
//
//The only difference is the node prefix, so these are recognisable in the model and can
//be stripped by anyone who wants them gone.
void AuExpManager::CaptureExtraMesh(const AuCarExpMesh* mesh, const char* label)
{
	if (!mesh || mesh->GetVertexCount() == 0)
	{
		return;
	}

	const std::wstring wide(label, label + strlen(label));

	CaptureFixture(mesh, wide.c_str());
}


//The same, for a mesh reused at a second place - the other bank of a V, a second turbo.
void AuExpManager::CaptureExtraMeshInstance(const AuCarExpMesh* mesh, const char* label,
	const float* matrix)
{
	if (!mesh || mesh->GetVertexCount() == 0 || !matrix)
	{
		return;
	}

	const std::wstring wide(label, label + strlen(label));

	CaptureFixture(mesh, wide.c_str(), matrix);
}


//The real rim, tyre and brakes for one axle.
//
//AddWheelPair is called once per axle and hands over ONE set of meshes for both corners,
//with LeftRimIsMirrored / RightRimIsMirrored saying which sides need flipping. So each
//mesh is captured once and then copied into both corners, mirrored where asked.
//
//Nothing is transformed into car space on the way: these hang off the WHEEL_xx dummies,
//which AC positions and spins itself, so they have to stay in their own hub-centred space.
//Automation's driver and bonnet cameras, in centimetres like everything else it hands over.
void AuExpManager::SetCameras(const AuCarExpVector& driver, float driverFov,
	const AuCarExpVector& bonnet, float bonnetFov)
{
	m_DriverCam = driver;
	m_BonnetCam = bonnet;
	m_DriverFov = driverFov;
	m_BonnetFov = bonnetFov;
	m_HaveCameras = true;
}


//WHICH CORNER A CAPTURED CHUNK ENDED UP ON.
//
//Automation hands over ONE wheel and one suspension assembly per axle, and this exporter
//copies each to both sides - so without this every corner mesh is called the same thing on
//the left as on the right. Content Manager logged "Duplicate name" for 14 to 31 meshes a car
//and renamed them itself to F_TYRE_0___$unique:0 and so on, REWRITING model.kn5 in place as
//it went, after which the installed model no longer matched what was exported.
//
//It also cost us the LOD lists: those name meshes to prioritise or remove, and a name shared
//by two meshes cannot point at either. The discs already had this treatment because
//brakes.ini's [DISCS_GRAPHICS] maps DISC_LF and DISC_RF to mesh names and simply cannot work
//with two meshes spelt the same - the same argument was always true of the rest.
//
//A SUFFIX, NOT A REPLACEMENT, deliberately: TYRE, RIM, HUB and CALIPER are all matched by
//substring elsewhere (isDiscMesh, isCornerMesh, the "RIM" test in the mirroring code), and
//appending leaves every one of those working.
static const char* CornerTag(int corner)
{
	static const char* tags[4] = { "LF", "RF", "LR", "RR" };

	return (corner >= 0 && corner < 4) ? tags[corner] : "XX";
}


void AuExpManager::CaptureWheels(const AuCarExpWheelData& wheelData, bool isFront)
{
	const AuCarExpMesh* meshes[2 + AuCarExpBrakeMeshType_Count] =
	{
		wheelData.TyreMesh, wheelData.RimMesh
	};

	for (int i = 0; i < AuCarExpBrakeMeshType_Count; i++)
	{
		meshes[2 + i] = wheelData.BrakeMeshes[i];
	}

	//Capture each one once, into the model's normal part list, then lift the new parts
	//back out - CaptureMesh is the only thing that knows how to split and remap a mesh,
	//and it only ever appends there.
	const size_t firstPart = m_Model.parts.size();

	//WHAT THE MATRICES SAY. The tyre is documented upstream as a template centred on its own
	//hub, so its transform should carry the placement if anything does - and the rim's
	//certainly should, because the brake meshes' transforms are read a few lines below and
	//these two are the only corner meshes whose transforms are ignored.
	{
		const int axle = isFront ? 0 : 1;

		m_TyreWidthSdk[axle] = wheelData.TyreWidth * 0.01f;

		if (wheelData.TyreMesh)
		{
			const float* m = wheelData.TyreMesh->GetTransform();

			m_TyreMatrix[axle][0] = m[12] * 0.01f;
			m_TyreMatrix[axle][1] = m[13] * 0.01f;
			m_TyreMatrix[axle][2] = m[14] * 0.01f;
			m_WheelMatrixKnown[axle] = true;
		}

		if (wheelData.RimMesh)
		{
			const float* m = wheelData.RimMesh->GetTransform();

			m_RimMatrix[axle][0] = m[12] * 0.01f;
			m_RimMatrix[axle][1] = m[13] * 0.01f;
			m_RimMatrix[axle][2] = m[14] * 0.01f;
			m_WheelMatrixKnown[axle] = true;
		}
	}

	//Named apart rather than all "BRAKE", because which one is the DISC decides which one
	//gets the glowing shader. The SDK's order is Hub, Disc, Caliper.
	const char* labels[2 + AuCarExpBrakeMeshType_Count] = { "TYRE", "RIM" };

	labels[2 + AuCarExpBrakeMeshType_Hub] = "HUB";
	labels[2 + AuCarExpBrakeMeshType_Disc] = "DISC";
	labels[2 + AuCarExpBrakeMeshType_Caliper] = "CALIPER";

	//Where the disc's chunks landed, so their materials can be cloned afterwards
	size_t discFirst = 0, discLast = 0;

	//And the tyre's, for the same reason - see the clone below
	size_t tyreFirst = 0, tyreLast = 0;

	//Nothing shared between the brake meshes: each carries its own matrix, and mixing them
	//up is what put the caliper through the middle of the disc.
	size_t hubFirst = 0, hubLast = 0;
	size_t brakePartFirst = m_Model.parts.size();

	for (int m = 0; m < 2 + AuCarExpBrakeMeshType_Count; m++)
	{
		if (!meshes[m] || meshes[m]->GetVertexCount() == 0)
		{
			continue;
		}

		//The tyre and rim are the wheel; everything past them is brake hardware
		if (m >= 2 && !m_ExportBrakes)
		{
			continue;
		}

		char prefix[64];
		sprintf_s(prefix, "%s_%s", isFront ? "F" : "R", labels[m]);

		const size_t before = m_Model.parts.size();

		CaptureMesh(meshes[m], prefix);

		if (m >= 2)
		{
			m_BrakeChunks += (int)(m_Model.parts.size() - before);

			//This mesh's own matrix, on this mesh's own chunks, straight away
			std::vector<AuExpKn5::MeshPart> justThis(
				m_Model.parts.begin() + before, m_Model.parts.end());

			TransformCornerMesh(justThis, meshes[m]->GetTransform());

			for (size_t c = 0; c < justThis.size(); c++)
			{
				m_Model.parts[before + c] = justThis[c];
			}
		}

		if (m == 0)
		{
			tyreFirst = before;
			tyreLast = m_Model.parts.size();
		}

		if (m == 2 + AuCarExpBrakeMeshType_Disc)
		{
			discFirst = before;
			discLast = m_Model.parts.size();
			m_DiscChunks += (int)(discLast - discFirst);
		}

		if (m == 2 + AuCarExpBrakeMeshType_Hub)
		{
			hubFirst = before;
			hubLast = m_Model.parts.size();
		}

		//EVERY BRAKE MESH'S MATRIX AND RAW BOX, not just the hub's.
		//
		//The hub was recorded alone because it was the piece that placed correctly next to a
		//suspension that did not. That left a caliper coming through a rim undiagnosable:
		//with only bounding boxes to go on there is no telling whether Automation sizes it
		//that way or we place it wrong.
		{
			const int axle = isFront ? 0 : 1;

			//0 hub, 1 suspension, 2 disc, 3 caliper, 4 tyre, 5 rim
			const int slot = (m == 0) ? 4 : ((m == 1) ? 5
				: ((m == 2 + AuCarExpBrakeMeshType_Hub) ? 0
				: ((m == 2 + AuCarExpBrakeMeshType_Disc) ? 2 : 3)));

			memcpy(m_CornerMatrix[axle][slot], meshes[m]->GetTransform(), sizeof(float) * 16);

			const AuCarExpVector lo = meshes[m]->GetMin();
			const AuCarExpVector hi = meshes[m]->GetMax();

			m_CornerRawMin[axle][slot][0] = lo.x * 0.01f;
			m_CornerRawMin[axle][slot][1] = lo.y * 0.01f;
			m_CornerRawMin[axle][slot][2] = lo.z * 0.01f;
			m_CornerRawMax[axle][slot][0] = hi.x * 0.01f;
			m_CornerRawMax[axle][slot][1] = hi.y * 0.01f;
			m_CornerRawMax[axle][slot][2] = hi.z * 0.01f;

			m_CornerMatrixKnown[axle][slot] = true;

			//AND WHAT THE VERTICES ACTUALLY MEASURE.
			//
			//The box above is what Automation SAYS the mesh spans. On the rim the two
			//disagree - the tyre matches its box to the millimetre while the rim comes out
			//half again larger radially - so the claim cannot be trusted on its own, and a
			//wheel of the wrong depth is exactly the kind of thing that hides in the gap.
			for (size_t c = before; c < m_Model.parts.size(); c++)
			{
				const std::vector<AuExpKn5::Vertex>& verts = m_Model.parts[c].vertices;

				for (size_t v = 0; v < verts.size(); v++)
				{
					const float p[3] = { verts[v].px, verts[v].py, verts[v].pz };

					if (!m_CornerVertKnown[axle][slot])
					{
						for (int a = 0; a < 3; a++)
						{
							m_CornerVertMin[axle][slot][a] = p[a];
							m_CornerVertMax[axle][slot][a] = p[a];
						}

						m_CornerVertKnown[axle][slot] = true;
						continue;
					}

					for (int a = 0; a < 3; a++)
					{
						if (p[a] < m_CornerVertMin[axle][slot][a])
							m_CornerVertMin[axle][slot][a] = p[a];
						if (p[a] > m_CornerVertMax[axle][slot][a])
							m_CornerVertMax[axle][slot][a] = p[a];
					}
				}
			}
		}

		//The first brake chunk of this axle, so the whole assembly can be shifted together
		if (m == 2)
		{
			brakePartFirst = before;
		}
	}

	//Put the brake assembly on the wheel centre by measuring it, not by trusting the matrix.
	//
	//The hub, the disc and the caliper are one rigid assembly and the hub is concentric with
	//the axle by definition - so wherever Automation's matrices happen to leave the assembly,
	//moving it so the HUB sits on the local origin puts the whole thing on the wheel centre
	//and keeps the caliper's offset from the disc intact.
	//
	//This is deliberately measured rather than computed. Two attempts at deriving the offset
	//from the matrix and the axle positions put the rear assembly two metres behind the car
	//and the fronts on the wrong side, because the convention Automation uses here is not the
	//one the fixtures use. The assembly's own geometry is not open to interpretation.
	{
		double ax = 0.0, ay = 0.0, az = 0.0;
		size_t an = 0;

		for (size_t c = hubFirst; c < hubLast; c++)
		{
			const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[c].vertices;

			for (size_t k = 0; k < v.size(); k++)
			{
				ax += v[k].px; ay += v[k].py; az += v[k].pz;
				an++;
			}
		}

		//No hub mesh on this car, so fall back to the disc - also concentric with the axle
		if (an == 0)
		{
			for (size_t c = discFirst; c < discLast; c++)
			{
				const std::vector<AuExpKn5::Vertex>& v = m_Model.parts[c].vertices;

				for (size_t k = 0; k < v.size(); k++)
				{
					ax += v[k].px; ay += v[k].py; az += v[k].pz;
					an++;
				}
			}
		}

		//AND IF THERE IS NO HUB AND NO DISC MESH, THE MATRIX. Measuring stays the primary
		//route - it is proven, and the warning above about deriving this from the matrix
		//still stands for anything CLEVERER than reading the translation straight out.
		//
		//But a car can send neither mesh. One did: a lifted truck reported "disc 0" and no
		//hub, so `an` was zero, this whole block was skipped, and the calipers were never
		//moved onto the wheel centre at all - they stayed where Automation's matrices left
		//them and floated in front of and behind the car, which is precisely the failure the
		//comment above describes.
		//
		//The raw translation is the same quantity the centroid measures. On a car where both
		//exist they agree to 7.7, 2.1 and 2.0 mm on the three axes. Translations are in
		//centimetres.
		const int hubAxle = isFront ? 0 : 1;

		if (an == 0 && m_CornerMatrixKnown[hubAxle][0])
		{
			ax = m_CornerMatrix[hubAxle][0][12] * 0.01;
			ay = m_CornerMatrix[hubAxle][0][13] * 0.01;
			az = m_CornerMatrix[hubAxle][0][14] * 0.01;
			an = 1;
		}

		if (an > 0)
		{
			const float dx = (float)(ax / (double)an);
			const float dy = (float)(ay / (double)an);
			const float dz = (float)(az / (double)an);

			//X is deliberately zeroed here as well, so the mirroring further down stays a
			//pure geometry flip and cannot move the assembly sideways. The real X offset -
			//the hub's position ALONG the axle - is put back in RebaseCorners, which is the
			//only place that knows the track.
			for (size_t c = brakePartFirst; c < m_Model.parts.size(); c++)
			{
				for (size_t k = 0; k < m_Model.parts[c].vertices.size(); k++)
				{
					m_Model.parts[c].vertices[k].px -= dx;
					m_Model.parts[c].vertices[k].py -= dy;
					m_Model.parts[c].vertices[k].pz -= dz;
				}
			}

			m_BrakeAnchorX = dx; m_BrakeAnchorY = dy; m_BrakeAnchorZ = dz;

			//Worth far more than just anchoring the brakes: a brake hub is concentric with
			//the axle, so its height IS the wheel centre's height, and subtracting the wheel
			//radius from it gives the ROAD. That is a measurement of the ground datum from
			//the car's own hardware, which nothing else here provides.
			m_BrakeHubY[isFront ? 0 : 1] = dy;
			m_BrakeHubX[isFront ? 0 : 1] = dx;
			m_BrakeHubKnown[isFront ? 0 : 1] = true;
		}
	}

	//THE TYRE GETS AC'S OWN TYRE SHADER, on a material of its own.
	//
	//Automation gives a tyre a flat tint and a normal map and no colour map at all, so the
	//maker's name and the size on the sidewall exist ONLY as relief. Lighting them with
	//ksPerPixelNM at a specular exponent of 30 - a pinpoint - left the lettering invisible,
	//while every stock car lights its tyres on ksTyres at an exponent of 5, a broad sheen
	//that rakes across raised edges and is what makes a sidewall readable.
	//
	//Cloned rather than flagged in place, exactly as the rotor is: a seal or a bush
	//elsewhere on the car may share the tyre's rubber material and must not follow it onto
	//a tyre shader. AC keys materials by name, so the clone takes its own name too.
	{
		//WHICH CHUNK IS ACTUALLY THE RUBBER.
		//
		//The tyre mesh arrives in more than one piece: the carcass, and a smaller ring on a
		//painted-metal material - 7353 vertices against 776 on the first car through here.
		//That ring is the rim flange and must not follow the rubber onto a tyre shader.
		//
		//Told apart by REACH. The mesh is centred on its own hub and spans plus and minus
		//its radius, so the carcass reaches the full outer radius while the flange stops at
		//the bead - 0.3075 against 0.2255 measured. Size would have worked here too and is
		//not the reason: a tyre split across two materials would defeat it, while reach is
		//the property that genuinely separates rubber from what sits inside it.
		float outermost = 0.0f;

		for (size_t c = tyreFirst; c < tyreLast; c++)
		{
			for (size_t v = 0; v < m_Model.parts[c].vertices.size(); v++)
			{
				const float py = m_Model.parts[c].vertices[v].py;
				const float pz = m_Model.parts[c].vertices[v].pz;
				const float r = sqrtf(py * py + pz * pz);

				if (r > outermost)
				{
					outermost = r;
				}
			}
		}

		//Cloned once per material, not once per chunk, or a tyre in several pieces would
		//register a fresh copy of the same material for each of them
		std::map<int, int> cloned;

		for (size_t c = tyreFirst; c < tyreLast; c++)
		{
			float reach = 0.0f;

			for (size_t v = 0; v < m_Model.parts[c].vertices.size(); v++)
			{
				const float py = m_Model.parts[c].vertices[v].py;
				const float pz = m_Model.parts[c].vertices[v].pz;
				const float r = sqrtf(py * py + pz * pz);

				if (r > reach)
				{
					reach = r;
				}
			}

			if (outermost <= 0.0f || reach < outermost * 0.9f)
			{
				continue;
			}

			const int from = m_Model.parts[c].material;

			std::map<int, int>::const_iterator seen = cloned.find(from);

			if (seen != cloned.end())
			{
				m_Model.parts[c].material = seen->second;
				continue;
			}

			AuExpKn5::Material clone = m_Model.materials[from];

			clone.tyre = true;
			clone.name += "_tyre";

			const int to = (int)m_Model.materials.size();

			m_Model.parts[c].material = to;
			m_Model.materials.push_back(clone);

			cloned[from] = to;
		}
	}

	//Give the rotor a material of its own before anything else touches it.
	//
	//AC drives a brake disc's heat glow off the SHADER, and CSP finds discs the same way -
	//its [BRAKEDISC_FX] section targets "shader:ksBrakeDisc?" rather than any mesh or
	//material name. So the shader is the whole opt-in, and the only work here is making
	//sure the disc does not share a material with the rest of the car: the rotor arrives on
	//a plain cast iron that the hub and the odd bracket use too, and they must not glow
	//with it. AC keys materials by name, so the clone needs its own name as well.
	for (size_t c = discFirst; c < discLast; c++)
	{
		AuExpKn5::Material clone = m_Model.materials[m_Model.parts[c].material];

		clone.brakeDisc = true;
		clone.name += "_disc";

		m_Model.parts[c].material = (int)m_Model.materials.size();
		m_Model.materials.push_back(clone);
	}

	std::vector<AuExpKn5::MeshPart> captured(
		m_Model.parts.begin() + firstPart, m_Model.parts.end());

	m_Model.parts.erase(m_Model.parts.begin() + firstPart, m_Model.parts.end());

	if (captured.empty())
	{
		return;
	}

	//THE RIM HAS TO BE ANCHORED ON THE WHEEL, THE SAME WAY THE BRAKE ASSEMBLY IS.
	//
	//The tyre arrives centred on the wheel - its own centroid is 0,0,0 - but the rim does
	//not, and nothing here was moving it. Measured across three cars, the rim's centroid
	//sits outboard of the tyre's by:
	//
	//    Bweb  0.03 to 0.04 m      looked acceptable
	//    GRPC  0.05 to 0.13 m      wheels visibly wrong
	//    GT3   0.06 to 0.18 m      rims mangled, one chunk 0.19 m BELOW the axle too
	//
	//so this was always broken and only ever looked all right on the car it was built
	//against. A rim and a tyre are concentric by construction, which makes the tyre the
	//reference: shift the rim as ONE GROUP until the two centroids agree.
	//
	//As one group, not chunk by chunk. A rim arrives split by material - spokes, barrel,
	//lip - and a spoke set's own centroid is nowhere near the axle, so centring each chunk
	//separately would pull the wheel apart.
	//
	//The tyre is left exactly where it is: its lowest point is the contact patch, which is
	//what the ground datum is measured from.
	{
		float tyreLo[3] = { 1e9f, 1e9f, 1e9f }, tyreHi[3] = { -1e9f, -1e9f, -1e9f };
		float rimLo[3] = { 1e9f, 1e9f, 1e9f }, rimHi[3] = { -1e9f, -1e9f, -1e9f };
		bool haveTyre = false, haveRim = false;

		for (size_t c = 0; c < captured.size(); c++)
		{
			const bool isRim = captured[c].name.find("RIM") != std::string::npos;
			const bool isTyre = captured[c].name.find("TYRE") != std::string::npos;

			if (!isRim && !isTyre)
			{
				continue;
			}

			float* lo = isRim ? rimLo : tyreLo;
			float* hi = isRim ? rimHi : tyreHi;

			for (size_t v = 0; v < captured[c].vertices.size(); v++)
			{
				const float pos[3] = { captured[c].vertices[v].px,
					captured[c].vertices[v].py, captured[c].vertices[v].pz };

				for (int a = 0; a < 3; a++)
				{
					if (pos[a] < lo[a]) lo[a] = pos[a];
					if (pos[a] > hi[a]) hi[a] = pos[a];
				}
			}

			if (isRim) haveRim = true; else haveTyre = true;
		}

		//THE TYRE'S OWN RADIUS, which is not the one Automation reports.
		//
		//Automation hands over a SINGLE wheel radius for the car. On nine of eleven cars
		//here that figure is the mesh exactly, front and rear - because those cars run the
		//same tyre at both ends. On the two STAGGERED cars it is neither: one reported
		//0.320 against meshes of 0.310 and 0.325, and a lifted truck reported 0.360
		//against 0.415 and 0.460, below both of its own tyres.
		//
		//Writing one radius to both axles then throws the RAKE away. That truck's rear
		//tyre is 45 mm taller than its front, which over a 3.371 m wheelbase is 0.76
		//degrees of nose-down attitude - visible, and missing from every export.
		//
		//Same standing as the track and the wheelbase before it: where Automation's
		//reported figure and its own meshes disagree, the meshes are where it actually
		//put the wheel.
		if (haveTyre)
		{
			const int axle = isFront ? 0 : 1;

			m_TyreMeshRadius[axle] = (tyreHi[1] - tyreLo[1]) * 0.5f;
		}

		//THE RIM'S RADIUS, MEASURED, for the same reason the tyre's is.
		//
		//Automation states a rim size in inches - 11 on a pedal car - and that is the nominal
		//bead diameter, not the mesh. Measured, that rim is 11.4 inches, so the sidewall came
		//out 40 mm against a real 35: fifteen percent too tall, and plainly visible on a small
		//car where the whole sidewall is 35 mm.
		if (haveRim)
		{
			const int axle = isFront ? 0 : 1;

			m_RimMeshRadius[axle] = (rimHi[1] - rimLo[1]) * 0.5f;
		}

		if (haveTyre && haveRim)
		{
			const int axleForShift = isFront ? 0 : 1;

			//X IS THE WHEEL'S OFFSET, AND MUST NOT BE CENTRED AWAY.
			//
			//Y and Z are right to centre: rim and tyre really are concentric about the axle,
			//and matching their centroids is what stopped rims sitting up to 0.19 m off it.
			//X is a different quantity. The rim's displacement from the tyre's centre IS the
			//wheel's offset - the thing that makes a wheel dished rather than flat - and
			//cancelling it flattened every wheel and sank its face six centimetres into the
			//tyre. That also made brakes look proud on three separate cars, because a rim
			//face that retreats inboard leaves the brake standing out.
			//
			//The offset comes from the two matrices. The rim's x reads an identical 0.85 on
			//both axles, which is why it was once dismissed as carrying no placement - but a
			//CONSTANT is exactly what an offset looks like, being a property of the wheel
			//rather than of the axle. Against tyre planes of 0.808 and 0.817 that gives 42
			//and 33 mm, and moving the rims out by exactly those figures in a finished model
			//made the wheels correct in game.
			//NEGATED, because +x in the corner's capture space points INBOARD.
			//
			//Determined by measurement, not by reasoning about the convention: applied
			//positive, the front rim moved from 0.769..0.847 to 0.727..0.805 - 42 mm the
			//wrong way. The same 42 mm applied OUTBOARD in a finished model was what made
			//the wheels correct in game. Both sides move symmetrically, so one sign serves.
			//THE DISH IS IN THE MESH, NOT IN THE MATRICES.
			//
			//This used to centre the rim on the tyre and then displace it by
			//`rim matrix x - tyre matrix x`. That difference is not the offset: the rim matrix
			//reads exactly 0.73 on BOTH axles of the car that exposed this while the tyre
			//matrices read 0.740222 and 0.768593. One rounded number for two different axles is
			//a nominal mounting position, and a dish taken from it is wrong by a different
			//amount at each end - which is why flipping its sign made the rear right and left
			//the front 40 mm too deep.
			//
			//The rim mesh already carries it. Captured in the corner's own space the tyre is
			//symmetric about the hub and the rim is not:
			//
			//    front tyre  -0.122649..+0.122649    front rim  -0.118219..+0.028047
			//    rear  tyre  -0.140612..+0.140612    rear  rim  -0.165100..+0.028047
			//
			//Same outer edge on both, different barrel length: one wheel design in two widths.
			//
			//So the rim's OUTBOARD EDGE is lined up with the tyre's, less a few millimetres for
			//the sidewall bulging past the flange, which is what a real wheel does. Checked
			//against both axles: the rear lands where the user confirmed it correct, and the
			//front lands where leaving it alone would have put it.
			//
			//+x in the corner's capture space points INBOARD, so the OUTBOARD edge is the
			//smaller x - which is why this reads Lo and not Hi.
			const float SIDEWALL_BULGE = 0.005f;

			const float shift[3] = {
				(tyreLo[0] + SIDEWALL_BULGE) - rimLo[0],
				(tyreLo[1] + tyreHi[1]) * 0.5f - (rimLo[1] + rimHi[1]) * 0.5f,
				(tyreLo[2] + tyreHi[2]) * 0.5f - (rimLo[2] + rimHi[2]) * 0.5f };

			for (size_t c = 0; c < captured.size(); c++)
			{
				if (captured[c].name.find("RIM") == std::string::npos)
				{
					continue;
				}

				for (size_t v = 0; v < captured[c].vertices.size(); v++)
				{
					captured[c].vertices[v].px += shift[0];
					captured[c].vertices[v].py += shift[1];
					captured[c].vertices[v].pz += shift[2];
				}
			}

			const int axle = isFront ? 0 : 1;

			m_RimShift[axle] = sqrtf(shift[0] * shift[0]
				+ shift[1] * shift[1] + shift[2] * shift[2]);
			m_RimShiftX[axle] = shift[0];
			m_RimShiftKnown[axle] = true;
		}
	}

	//LF, RF, LR, RR - the order the writer uses. Left is +x, matching Kunos.
	const int leftCorner = isFront ? 0 : 2;
	const int rightCorner = isFront ? 1 : 3;



	//The two wheels on an axle MUST be mirror images of each other. Automation reports
	//which side it mirrors, but on a real car both flags came back the same, so both
	//corners got an identical copy - and a rim authored for one side, used unmirrored on
	//the other, shows its back face. That is the "inside out on one side" this fixes.
	//
	//The flags are honoured when they already disagree; when they agree the right side is
	//flipped so the pair is a mirror either way.
	bool mirror[2] = { wheelData.LeftRimIsMirrored, wheelData.RightRimIsMirrored };

	if (mirror[0] == mirror[1])
	{
		//The LEFT side is the one that needs it. Measured, not reasoned: with neither side
		//mirrored the left rendered inside out and the right was correct, and mirroring the
		//right instead put both of them inside out.
		mirror[0] = !mirror[1];
	}

	const int corner[2] = { leftCorner, rightCorner };

	//Recorded for the report: if the wrong side ends up mirrored, these say whether the
	//flags were wrong or the choice above was
	m_WheelMirrorFlags[isFront ? 0 : 1][0] = wheelData.LeftRimIsMirrored;
	m_WheelMirrorFlags[isFront ? 0 : 1][1] = wheelData.RightRimIsMirrored;
	m_WheelMirrorUsed[isFront ? 0 : 1][0] = mirror[0];
	m_WheelMirrorUsed[isFront ? 0 : 1][1] = mirror[1];

	//THE TYRE IS TURNED ROUND, NOT MIRRORED.
	//
	//A rim is handed - spokes can sweep one way - so Automation asks for one side to be a
	//mirror image, and the rim gets exactly that. A tyre is not: on a real car the left tyre is
	//the same tyre as the right, rotated half a turn about the vertical, so the writing on its
	//sidewall still reads forwards. Mirrored, it read backwards. Reported 2026-12-01 as
	//"GOODYEAR" coming out "RAEYDOOG" down one side of a player's car. Mirroring also flipped
	//the handedness of the tread's normal map, so the relief was inverted on that side too.
	//
	//Half a turn about y through the tyre's own centre: x and z negate about it, y is kept, and
	//because a rotation keeps handedness the winding stays as it is. The tyre is symmetric about
	//the hub in x (captured -0.1226..+0.1226), so it lands exactly where the mirror put it.
	float tyreZLo = 1e9f, tyreZHi = -1e9f;

	for (size_t c = 0; c < captured.size(); c++)
	{
		if (captured[c].name.find("TYRE") == std::string::npos)
		{
			continue;
		}

		for (size_t v = 0; v < captured[c].vertices.size(); v++)
		{
			if (captured[c].vertices[v].pz < tyreZLo) tyreZLo = captured[c].vertices[v].pz;
			if (captured[c].vertices[v].pz > tyreZHi) tyreZHi = captured[c].vertices[v].pz;
		}
	}

	const float tyreZ2 = tyreZLo <= tyreZHi ? tyreZLo + tyreZHi : 0.0f;

	for (int side = 0; side < 2; side++)
	{
		for (size_t c = 0; c < captured.size(); c++)
		{
			AuExpKn5::MeshPart part = captured[c];

			if (mirror[side] && part.name.find("TYRE") != std::string::npos)
			{
				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					part.vertices[v].px = -part.vertices[v].px;
					part.vertices[v].pz = tyreZ2 - part.vertices[v].pz;
					part.vertices[v].nx = -part.vertices[v].nx;
					part.vertices[v].nz = -part.vertices[v].nz;
					part.vertices[v].tx = -part.vertices[v].tx;
					part.vertices[v].tz = -part.vertices[v].tz;
				}
			}
			else if (mirror[side])
			{
				//Mirroring reverses handedness, so the winding has to come back with it or
				//the whole wheel renders inside out. This is the same trap the generated
				//cylinders fell into: a mirrored copy looked right in a bounding box and
				//wrong on screen.
				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					part.vertices[v].px = -part.vertices[v].px;
					part.vertices[v].nx = -part.vertices[v].nx;
					part.vertices[v].tx = -part.vertices[v].tx;
				}

				for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
				{
					const unsigned short swap = part.indices[t + 1];
					part.indices[t + 1] = part.indices[t + 2];
					part.indices[t + 2] = swap;
				}
			}

			//A DISC NEEDS A NAME OF ITS OWN PER CORNER.
			//
			//Everything here is one captured chunk copied to both sides, so both front
			//discs came out called F_DISC_0 - and brakes.ini's [DISCS_GRAPHICS] maps
			//DISC_LF and DISC_RF to MESH names, which it cannot do if the two are spelt the
			//same. Renamed on the way into the corner, which also matches what the stock
			//cars call them.
			if (part.name.find("DISC") != std::string::npos)
			{
				char named[64];

				sprintf_s(named, "DISC_%s_%u", CornerTag(corner[side]),
					(unsigned int)m_Model.wheels[corner[side]].size());

				part.name = named;

				//The first one is the one brakes.ini names. A disc that arrives split
				//across several chunks still glows on the piece AC is pointed at, which is
				//better than naming a chunk that might not be the rotor face.
				if (m_DiscMeshName[corner[side]].empty())
				{
					m_DiscMeshName[corner[side]] = named;
				}
			}
			else
			{
				//The tyre, the rim, the hub and the caliper, for exactly the reason spelt
				//out above the disc. They keep their own name and gain the corner, because
				//code elsewhere looks for "RIM", "HUB" and "CALIPER" inside it.
				part.name += "_";
				part.name += CornerTag(corner[side]);
			}

			m_Model.wheels[corner[side]].push_back(part);
		}
	}

	CaptureSuspension(wheelData, isFront, leftCorner, rightCorner);
}


//Applies a corner mesh's own matrix, and nothing else.
//
//The brake meshes arrive about their own origin at an UNMORPHED size - the materials are
//named ..._Morphable and the sizing lives in the matrix, so a disc came out 0.100 m across
//inside a 0.615 m tyre.
//
//Every mesh has its OWN matrix. Reusing one for the hub, the disc and the caliper put the
//caliper through the middle of the disc, so this is called once per mesh as it is captured
//and never for a group.
//
//What it deliberately does NOT do is rebase onto the hub. That needs the track and the axle
//positions, and those arrive from the Lua - which may not have run yet when Automation hands
//over a wheel. Doing it here silently compared everything against a hub at the origin, and
//since a point is exactly as far from itself as it is from itself, the test came out "no
//rebase needed" every single time. RebaseCorners does it later, when the numbers exist.
void AuExpManager::TransformCornerMesh(std::vector<AuExpKn5::MeshPart>& parts,
	const float* matrix)
{
	if (parts.empty() || !matrix)
	{
		return;
	}

	const PlacementReading best = Placement_RowVector;

	for (size_t i = 0; i < parts.size(); i++)
	{
		for (size_t v = 0; v < parts[i].vertices.size(); v++)
		{
			AuExpKn5::Vertex& vert = parts[i].vertices[v];

			//Back to centimetres, because the matrix works in Automation's units
			float x = vert.px * 100.0f;
			float y = vert.py * 100.0f;
			float z = vert.pz * 100.0f;

			Place(matrix, best, false, x, y, z);

			vert.px = x * 0.01f;
			vert.py = y * 0.01f;
			vert.pz = z * 0.01f;

			PlaceNormal(matrix, best, false, vert.nx, vert.ny, vert.nz);
		}
	}
}


//Moves the brake and suspension meshes out of the body's space and into the space of the
//dummy they hang from.
//
//Run at the end, when the track, the axles and the body offset are all known. Tyres and rims
//are left alone: those arrive about the hub already and are the reference everything else was
//measured against, so they are picked out by name rather than by position.
void AuExpManager::RebaseCorners()
{
	if (!m_Geometry.IsValid())
	{
		return;
	}

	//LF, RF, LR, RR - which SIDE each corner is on, and nothing more. This used to be built
	//from the track, which read like a position and never was one: only its sign was ever
	//looked at. Left as a bare sign so nobody has to check again.
	const float hubSide[4] = { 1.0f, -1.0f, 1.0f, -1.0f };

	const float hubY[4] = {
		m_Geometry.wheelRadiusFront, m_Geometry.wheelRadiusFront,
		m_Geometry.wheelRadiusRear, m_Geometry.wheelRadiusRear };

	//HALF THE WHEELBASE, because that is what the writer puts the dummies at - not
	//axleFront and axleRear, which are a different pair of numbers and were 11 cm out.
	//If these two ever disagree the suspension hangs off the car, so they must read from
	//the same place.
	const float halfWheelbase = m_Geometry.wheelbase * 0.5f;

	const float hubZ[4] = { halfWheelbase, halfWheelbase, -halfWheelbase, -halfWheelbase };

	//The dummies sit at the wheel radius above the ROAD, and the road is at groundY in the
	//body's raw space - so the hub in that space is radius + groundY.
	const float ground = m_Geometry.groundKnown ? m_Geometry.groundY : 0.0f;

	//The body offset, for the meshes that went through a matrix. A fixture's matrix leaves it
	//in the PLACED space and this is what brings it back to the body's raw space; the same is
	//true of the suspension. The brakes do not need it - they are anchored on their own hub.
	const float offX = m_BodyOffsetX * 0.01f;
	const float offY = m_BodyOffsetY * 0.01f;
	const float offZ = m_BodyOffsetZ * 0.01f;

	m_SuspMoved = 0;
	m_BrakesAnchored = 0;

	//ONE INBOARD SHIFT FOR THE WHOLE CAR, WORKED OUT BEFORE ANY CORNER IS TOUCHED.
	//
	//This used to be computed per axle as `hub - wheelPlane`, which put the front 34 mm
	//inboard and the rear only 13.6 mm, and the rear calipers came through the rim. The two
	//hubs measure 0.6524 and 0.6515 - the same casting, delivered once per axle at the same
	//nominal spot - while the wheel planes differ by 21.6 mm. So nearly all of that 20 mm
	//gap was the wheel planes, not the hubs, and it described nothing real.
	//
	//The most inboard of the two is taken for both. Consistent, because the casting is
	//common; and safe in the one direction that matters, because a brake can sit further
	//inside the wheel but never outside the rim it lives in.
	float sharedInboard = 0.0f;

	for (int axle = 0; axle < 2; axle++)
	{
		if (!m_BrakeHubKnown[axle])
		{
			continue;
		}

		const float candidate = m_BrakeHubX[axle] - HalfTrack(axle);

		//Never outboard, and the deepest wins
		if (candidate < sharedInboard)
		{
			sharedInboard = candidate;
		}
	}

	for (int c = 0; c < 4; c++)
	{
		std::vector<AuExpKn5::MeshPart>* lists[2] = { &m_Model.wheels[c], &m_Model.susp[c] };

		for (int l = 0; l < 2; l++)
		{
			for (size_t i = 0; i < lists[l]->size(); i++)
			{
				AuExpKn5::MeshPart& part = (*lists[l])[i];

				const bool suspension = part.name.find("SUSP") != std::string::npos;

				const bool brake = part.name.find("HUB") != std::string::npos
					|| part.name.find("DISC") != std::string::npos
					|| part.name.find("CALIPER") != std::string::npos;

				if (suspension)
				{
					//The body offset only. These hang off BODY rather than off the corner,
					//so they stay in the body's own space and BODY's lift carries them - the
					//hub is deliberately NOT subtracted here.
					for (size_t v = 0; v < part.vertices.size(); v++)
					{
						part.vertices[v].px -= offX;
						part.vertices[v].py -= offY;
						part.vertices[v].pz -= offZ;

						//Same round trip as the fixtures - this went through a matrix too
						BodyUnrotate(part.vertices[v].px, part.vertices[v].py,
							part.vertices[v].pz);

						BodyUnrotateNormal(part.vertices[v].nx, part.vertices[v].ny,
							part.vertices[v].nz);
					}

					m_SuspMoved++;
				}
				else if (brake)
				{
					//Anchoring the assembly on its own hub centroid is right for Y and Z,
					//where the hub really is concentric with the axle - but NOT for X. The
					//hub's centroid sits wherever its casting happens to sit ALONG the axle,
					//measured 0.6524 against a wheel plane at 0.6650, so zeroing it pushed the
					//whole assembly 13 mm outboard and the disc clipped the rim.
					//
					//Sign follows the corner: inboard is -x on the left and +x on the right.
					const int axle = c < 2 ? 0 : 1;

					if (!m_BrakeHubKnown[axle])
					{
						continue;
					}

					//Worked out once for the car, above - see the note there for why this
					//is not per axle.
					const float delta = (hubSide[c] > 0.0f) ? sharedInboard : -sharedInboard;

					for (size_t v = 0; v < part.vertices.size(); v++)
					{
						part.vertices[v].px += delta;
					}

					m_BrakeInboardShift = delta > 0.0f ? delta : -delta;
				}
				else
				{
					continue;
				}

				m_BrakesAnchored++;
			}
		}
	}

	//NO PART OF A BRAKE MAY SIT OUTBOARD OF THE WHEEL'S CENTRE PLANE.
	//
	//A disc or a drum lives in the INNER half of its wheel - that is what wheel offset is
	//for, and it is why the rim dishes out around the brake. Anything past centre shows
	//through the face of the wheel, and on an open or spoked wheel it is unmissable: a drum
	//car came through with the drum visible through all four wheels and through the rear
	//spats, and making the brake material glow in the installed model confirmed it was this
	//mesh and nothing else.
	//
	//The existing shift above cannot catch it. That one is `hub - wheelPlane` clamped so the
	//assembly is never pushed OUTBOARD, and on the car in question the hub measures outboard
	//of the wheel plane on both axles - so the clamp switched the whole correction off and
	//the report read "brakes pulled inboard off the wheel plane by 0 m". It prevents pushing
	//the brake out; nothing was pulling it in.
	//
	//Applied per corner and only by the amount actually protruding, so a brake that already
	//sits inboard is not moved at all.
	for (int c = 0; c < 4; c++)
	{
		const int axle = c < 2 ? 0 : 1;
		const float plane = HalfTrack(axle);

		if (!(plane > 0.1f))
		{
			continue;
		}

		//How far out the outermost brake vertex reaches, as a distance from the car's
		//centre line so both sides read the same way
		float reach = 0.0f;
		bool any = false;

		std::vector<AuExpKn5::MeshPart>* lists[2] = { &m_Model.wheels[c], &m_Model.susp[c] };

		for (int l = 0; l < 2; l++)
		{
			for (size_t i = 0; i < lists[l]->size(); i++)
			{
				const AuExpKn5::MeshPart& part = (*lists[l])[i];

				const bool brake = part.name.find("HUB") != std::string::npos
					|| part.name.find("DISC") != std::string::npos
					|| part.name.find("CALIPER") != std::string::npos;

				if (!brake)
				{
					continue;
				}

				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					//The corner meshes are hub-local by this point, so the wheel's centre
					//plane is the origin and reaching past it means a positive x on the
					//left and a negative one on the right
					const float out = hubSide[c] > 0.0f
						? part.vertices[v].px : -part.vertices[v].px;

					if (!any || out > reach)
					{
						reach = out;
						any = true;
					}
				}
			}
		}

		if (!any || reach <= 0.0f)
		{
			continue;
		}

		//Pull it in by exactly what protrudes, and no more
		const float pull = hubSide[c] > 0.0f ? -reach : reach;

		for (int l = 0; l < 2; l++)
		{
			for (size_t i = 0; i < lists[l]->size(); i++)
			{
				AuExpKn5::MeshPart& part = (*lists[l])[i];

				const bool brake = part.name.find("HUB") != std::string::npos
					|| part.name.find("DISC") != std::string::npos
					|| part.name.find("CALIPER") != std::string::npos;

				if (!brake)
				{
					continue;
				}

				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					part.vertices[v].px += pull;
				}
			}
		}

		m_BrakesClamped++;

		if (reach > m_BrakeClampMax)
		{
			m_BrakeClampMax = reach;
		}
	}

	//A ROTOR IS CONCENTRIC WITH THE AXLE. IT WAS NOT.
	//
	//Reported 2026-09-22: on some cars the brake disc does not seem to spin about its centre and
	//looks unbalanced. Measured on every installed export, and it is every car: fitting a circle
	//to the rotor's outer edge puts its centre 1.6 to 3.4 mm off the wheel's axis, and always the
	//same way - down and back, in both axes at once, at a steady 1.7% of the disc's own radius.
	//The Beret's rotor is a clean ring, round to a tenth of a millimetre, and still 1.9 mm off
	//centre, so this is not mesh noise: the brake assembly arrives slightly off the axle and the
	//morph matrix scales that offset up with the disc.
	//
	//The tyre and the rim sit at dead zero, so the wheel node is where it should be. The hub and
	//the caliper are off by the same small amount, but they hang on SUSP_xx and never turn, so
	//nobody can see it. The DISC is the one that spins, and an eccentric spinning ring reads
	//instantly as a buckled disc.
	//
	//So the rotor is put on the axis, as a group - several chunks of one disc keep their
	//relationship - and only across the plane it turns in. Nothing moves along the axle: that is
	//what the inboard shift and the clamp above are for, and they are about where the disc sits
	//inside the wheel rather than about what it spins around.
	for (int c = 0; c < 4; c++)
	{
		float lo[2] = { 1e9f, 1e9f }, hi[2] = { -1e9f, -1e9f };
		bool any = false;

		for (size_t i = 0; i < m_Model.wheels[c].size(); i++)
		{
			const AuExpKn5::MeshPart& part = m_Model.wheels[c][i];

			if (part.name.find("DISC") == std::string::npos)
			{
				continue;
			}

			for (size_t v = 0; v < part.vertices.size(); v++)
			{
				const float at[2] = { part.vertices[v].py, part.vertices[v].pz };

				for (int a = 0; a < 2; a++)
				{
					lo[a] = at[a] < lo[a] ? at[a] : lo[a];
					hi[a] = at[a] > hi[a] ? at[a] : hi[a];
				}

				any = true;
			}
		}

		if (!any)
		{
			continue;
		}

		//The midpoint of the extremes, which for a ring IS its centre however coarse the ring
		//is - and it agrees with a least-squares circle fit to within 0.2 mm on every car here.
		const float shift[2] = { -(lo[0] + hi[0]) * 0.5f, -(lo[1] + hi[1]) * 0.5f };
		const float moved = sqrtf(shift[0] * shift[0] + shift[1] * shift[1]);

		if (moved < 1e-5f)
		{
			continue;
		}

		//THE HUB GOES WITH IT. It now turns with the disc on DISC_xx (see the writer), so it
		//has to turn about the same centre - it arrives off by the same 1.7% as the rotor,
		//being part of the same assembly. Measured from the rotor alone, because a clean ring
		//says where the centre is and a hub with five bolt bosses does not.
		for (size_t i = 0; i < m_Model.wheels[c].size(); i++)
		{
			AuExpKn5::MeshPart& part = m_Model.wheels[c][i];

			if (part.name.find("DISC") == std::string::npos
				&& part.name.find("HUB") == std::string::npos)
			{
				continue;
			}

			for (size_t v = 0; v < part.vertices.size(); v++)
			{
				part.vertices[v].py += shift[0];
				part.vertices[v].pz += shift[1];
			}
		}

		m_DiscsRecentred++;

		if (moved > m_DiscRecentred)
		{
			m_DiscRecentred = moved;
		}
	}

	//THE CALIPER, OPENED TO FIT ITS DISC.
	//
	//Reported 2026-09-26: the disc "clips through the caliper at certain points in the rotation".
	//A probe in the game showed AC turns DISC_xx exactly about its own axis, and the rotor is
	//round, flat and centred to 0.1 mm - so the fault is not the spin. It is the fit. Measured on
	//every installed export, Automation's pads sit 0.5 to 5.7 mm apart while the disc between
	//them is 9 to 26 mm thick, and the gap is not even centred on it: on the 1000R the disc runs
	//from 41.9 to 22.2 mm inboard and the pads part at 25.8. Discs are vented - 1569 of the
	//1000R's 1645 rotor vertices are vanes between the faces - so as it turns, vane after vane
	//sweeps through the pads and the caliper body. Automation's showroom never turns a wheel.
	//
	//So each caliper is split at the gap between its pads and each half moved OUT along the
	//axle until its pad face stands 0.5 mm off the disc face - only ever away from the disc,
	//never towards it. What sits inside the disc's bore is the bracket, which bolts to the
	//upright, and it stays put. Faces that cross from one half to the other stretch to suit;
	//those that end up INSIDE the spinning disc are dropped, because nothing real is there -
	//the disc is. Measured on seven cars that takes what the disc passes through from thousands
	//of samples to none, and the outboard half - the one seen through the spokes - moves 3 to 7
	//mm. The inboard half, behind the disc, takes the rest.
	m_CalipersOpened = 0;
	m_CaliperOpenInboard = 0.0f;
	m_CaliperOpenOutboard = 0.0f;
	m_CaliperFacesDropped = 0;

	{
		const float CLEAR = 0.0005f;      //each pad face this far off its disc face
		const float PADREACH = 0.012f;    //a real gap has pad material this close on both sides
		const float KEEP = 0.005f;        //this far inside the disc's bore is bracket: left alone
		const float MOST = 0.030f;        //a half that must move further is not understood
		const float SKIN = 0.0003f;       //inside the disc by more than this is inside it

		for (int c = 0; c < 4; c++)
		{
			std::vector<AuExpKn5::MeshPart>& parts = m_Model.wheels[c];

			float dlo = 1e9f, dhi = -1e9f, rin = 1e9f, rout = 0.0f;
			bool anyDisc = false;

			for (size_t i = 0; i < parts.size(); i++)
			{
				if (parts[i].name.find("DISC") == std::string::npos)
				{
					continue;
				}

				for (size_t v = 0; v < parts[i].vertices.size(); v++)
				{
					const AuExpKn5::Vertex& p = parts[i].vertices[v];
					const float r = sqrtf(p.py * p.py + p.pz * p.pz);

					dlo = p.px < dlo ? p.px : dlo;
					dhi = p.px > dhi ? p.px : dhi;
					rin = r < rin ? r : rin;
					rout = r > rout ? r : rout;
					anyDisc = true;
				}
			}

			if (!anyDisc || !(dhi > dlo) || !(rout > rin))
			{
				continue;
			}

			//Where along the axle the caliper has material, across the disc's own ring
			std::vector<float> xs;

			for (size_t i = 0; i < parts.size(); i++)
			{
				if (parts[i].name.find("CALIPER") == std::string::npos)
				{
					continue;
				}

				for (size_t v = 0; v < parts[i].vertices.size(); v++)
				{
					const AuExpKn5::Vertex& p = parts[i].vertices[v];
					const float r = sqrtf(p.py * p.py + p.pz * p.pz);

					if (r > rin && r < rout)
					{
						xs.push_back(p.px);
					}
				}
			}

			if (xs.size() < 20)
			{
				continue;
			}

			std::sort(xs.begin(), xs.end());

			//THE GAP BETWEEN THE PADS: the widest empty stretch whose middle lies within the
			//disc's thickness, with pad on BOTH sides of it. The inside of a pad is empty of
			//vertices too, but it has no pad on its far side within reach.
			float glo = 0.0f, ghi = 0.0f;
			bool found = false;

			for (size_t k = 0; k + 1 < xs.size(); k++)
			{
				const float a = xs[k], b = xs[k + 1];
				const float mid = (a + b) * 0.5f;

				if (!(b > a) || mid < dlo || mid > dhi)
				{
					continue;
				}

				const size_t below = (size_t)(std::upper_bound(xs.begin(), xs.end(), a)
					- std::lower_bound(xs.begin(), xs.end(), a - PADREACH));
				const size_t above = (size_t)(std::upper_bound(xs.begin(), xs.end(), b + PADREACH)
					- std::lower_bound(xs.begin(), xs.end(), b));

				if (below < 10 || above < 10)
				{
					continue;
				}

				if (!found || b - a > ghi - glo)
				{
					glo = a;
					ghi = b;
					found = true;
				}
			}

			if (!found)
			{
				continue;
			}

			const float split = (glo + ghi) * 0.5f;
			float low = (dlo - CLEAR) - glo;
			float high = (dhi + CLEAR) - ghi;

			low = low < 0.0f ? low : 0.0f;
			high = high > 0.0f ? high : 0.0f;

			if (-low > MOST || high > MOST || (low == 0.0f && high == 0.0f))
			{
				continue;
			}

			for (size_t i = 0; i < parts.size(); i++)
			{
				AuExpKn5::MeshPart& part = parts[i];

				if (part.name.find("CALIPER") == std::string::npos)
				{
					continue;
				}

				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					AuExpKn5::Vertex& p = part.vertices[v];

					if (sqrtf(p.py * p.py + p.pz * p.pz) < rin - KEEP)
					{
						continue;
					}

					p.px += p.px < split ? low : high;
				}

				//AND WHAT NOW RUNS THROUGH THE DISC GOES: a face with its centre OR the middle
				//of any edge inside the spinning disc - within its ring, between its faces. The
				//centre alone was not enough: faces stretched across the opening could have it
				//just outside while a sliver still cut 25 mm into the disc (GT3, 180STR).
				std::vector<unsigned short> kept;

				for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
				{
					const AuExpKn5::Vertex* tri[3] =
					{
						&part.vertices[part.indices[t]],
						&part.vertices[part.indices[t + 1]],
						&part.vertices[part.indices[t + 2]]
					};

					float probe[4][3];

					for (int k = 0; k < 3; k++)
					{
						const AuExpKn5::Vertex& a = *tri[k];
						const AuExpKn5::Vertex& b = *tri[(k + 1) % 3];

						probe[k][0] = (a.px + b.px) * 0.5f;
						probe[k][1] = (a.py + b.py) * 0.5f;
						probe[k][2] = (a.pz + b.pz) * 0.5f;
					}

					probe[3][0] = (tri[0]->px + tri[1]->px + tri[2]->px) / 3.0f;
					probe[3][1] = (tri[0]->py + tri[1]->py + tri[2]->py) / 3.0f;
					probe[3][2] = (tri[0]->pz + tri[1]->pz + tri[2]->pz) / 3.0f;

					bool through = false;

					for (int k = 0; k < 4 && !through; k++)
					{
						const float r = sqrtf(probe[k][1] * probe[k][1] + probe[k][2] * probe[k][2]);

						through = r > rin && r < rout && probe[k][0] > dlo + SKIN && probe[k][0] < dhi - SKIN;
					}

					if (through)
					{
						m_CaliperFacesDropped++;
						continue;
					}

					kept.push_back(part.indices[t]);
					kept.push_back(part.indices[t + 1]);
					kept.push_back(part.indices[t + 2]);
				}

				part.indices.swap(kept);
			}

			//A chunk with every face inside the disc is no chunk at all
			for (size_t i = parts.size(); i-- > 0; )
			{
				if (parts[i].name.find("CALIPER") != std::string::npos && parts[i].indices.empty())
				{
					parts.erase(parts.begin() + (std::ptrdiff_t)i);
				}
			}

			m_CalipersOpened++;

			//Lower x is inboard on the left and outboard on the right
			const float inboardMove = hubSide[c] > 0.0f ? -low : high;
			const float outboardMove = hubSide[c] > 0.0f ? high : -low;

			if (inboardMove > m_CaliperOpenInboard)
			{
				m_CaliperOpenInboard = inboardMove;
			}

			if (outboardMove > m_CaliperOpenOutboard)
			{
				m_CaliperOpenOutboard = outboardMove;
			}
		}
	}
}



//THE COILOVER, FOUND IN THE SWINGING HALF AND TAKEN OUT OF IT.
//
//Reported 2026-09-26, the first time the swinging suspension was seen in game: the arms moved,
//"but the spring and damper just move around instead of compressing". Of course they did - they
//were part of the rigid assembly turning about its inboard edge. A coilover is the one part of a
//corner whose two ends belong to different things: the top to the body, the bottom to the arm.
//
//FINDING IT. Measured on the installed exports, a corner splits into 33 to 42 physical parts, and
//the spring is unmistakable once the question is right: cut a part across its long axis into thin
//slices and ask how much of the circle each slice fills. A tube fills nearly all of it - the
//damper bodies measure 310 to 339 degrees - while a helix only fills the arc its wire passes
//through at that height: every red spring on the Bweb family measures 166 to 169. Short solid
//pieces cover little too, which is why the spring must also be long, near-vertical and HOLLOW -
//its inside radius at least 0.4 of its outside. A corner with no spring (the Beret has only a
//damper tube there) seeds on the longest damper tube instead, and telescopes without compressing.
//
//WHAT GOES WITH IT is everything coaxial with that seed: every vertex of the part within the
//spring's radius plus 15 mm of its axis, and within 25 cm below it or 10 cm above. That takes the
//damper body, its sleeve, the spring perches and the eye bushes, and leaves the arm's own clevis
//(7.7 cm out) and the upright (12 cm out) on the arm where they belong.
//
//THE TWO ENDS. The top is the highest point of the group, where it meets the tower; the bottom is
//the lowest eye, where it meets the arm and so where it will be carried from. Parts above halfway
//go with the top, parts below with the bottom, and the spring hangs from its own top end and is
//scaled along its length by exactly the change in distance between the two. The script works all
//of that out from where the ARM's node actually is each frame, so the bottom cannot come away
//from the arm whatever convention CSP turns nodes by.
namespace
{
	//One physical part of a corner: the triangles of one chunk that share vertices
	struct CoilPiece
	{
		size_t part = 0;
		std::vector<size_t> tris;
		std::vector<unsigned short> verts;
		float c[3] = { 0.0f, 0.0f, 0.0f };
		float a[3] = { 0.0f, 1.0f, 0.0f };
		float lo = 0.0f, hi = 0.0f;
		float rmin = 0.0f, rmax = 0.0f;
		float cover = 360.0f;
	};

	//Weld by position and walk the triangles, the same rule SplitSuspensionForTravel cuts by
	void CoilPieces(const AuExpKn5::MeshPart& part, size_t index, std::vector<CoilPiece>& out)
	{
		std::map<long long, int> welded;
		std::vector<int> label(part.vertices.size(), 0);

		for (size_t v = 0; v < part.vertices.size(); v++)
		{
			const long long key =
				(long long)(part.vertices[v].px * 2000.0f + 0.5f) * 40000000LL
				+ (long long)(part.vertices[v].py * 2000.0f + 0.5f) * 20000LL
				+ (long long)(part.vertices[v].pz * 2000.0f + 0.5f);

			std::map<long long, int>::iterator found = welded.find(key);

			if (found == welded.end())
			{
				const int next = (int)welded.size();
				welded[key] = next;
				label[v] = next;
			}
			else
			{
				label[v] = found->second;
			}
		}

		std::vector<int> parent(welded.size());

		for (size_t k = 0; k < parent.size(); k++)
		{
			parent[k] = (int)k;
		}

		struct Find
		{
			static int Of(std::vector<int>& p, int a)
			{
				while (p[a] != a)
				{
					p[a] = p[p[a]];
					a = p[a];
				}

				return a;
			}
		};

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const int a = Find::Of(parent, label[part.indices[t]]);
			const int b = Find::Of(parent, label[part.indices[t + 1]]);
			const int d = Find::Of(parent, label[part.indices[t + 2]]);

			parent[a] = b;
			parent[Find::Of(parent, b)] = d;
		}

		std::map<int, size_t> pieceOf;
		std::vector<char> seen(part.vertices.size(), 0);

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const int root = Find::Of(parent, label[part.indices[t]]);
			std::map<int, size_t>::iterator at = pieceOf.find(root);
			size_t which = 0;

			if (at == pieceOf.end())
			{
				which = out.size();
				pieceOf[root] = which;
				out.push_back(CoilPiece());
				out.back().part = index;
			}
			else
			{
				which = at->second;
			}

			out[which].tris.push_back(t);

			for (int k = 0; k < 3; k++)
			{
				const unsigned short v = part.indices[t + k];

				if (!seen[v])
				{
					seen[v] = 1;
					out[which].verts.push_back(v);
				}
			}
		}
	}

	//Centroid, long axis, extent and bore - and the slice coverage that tells a helix
	void DescribeCoilPiece(const AuExpKn5::MeshPart& part, CoilPiece& piece)
	{
		const size_t n = piece.verts.size();

		if (n == 0)
		{
			return;
		}

		double c[3] = { 0.0, 0.0, 0.0 };

		for (size_t i = 0; i < n; i++)
		{
			const AuExpKn5::Vertex& v = part.vertices[piece.verts[i]];
			c[0] += v.px; c[1] += v.py; c[2] += v.pz;
		}

		for (int k = 0; k < 3; k++)
		{
			c[k] /= (double)n;
			piece.c[k] = (float)c[k];
		}

		double m[3][3] = { { 0.0 } };

		for (size_t i = 0; i < n; i++)
		{
			const AuExpKn5::Vertex& v = part.vertices[piece.verts[i]];
			const double d[3] = { v.px - c[0], v.py - c[1], v.pz - c[2] };

			for (int r = 0; r < 3; r++)
			{
				for (int k = 0; k < 3; k++)
				{
					m[r][k] += d[r] * d[k];
				}
			}
		}

		//The LONG AXIS by power iteration. Started off every plane of symmetry, so an axis-aligned
		//part cannot trap it on its second axis.
		double a[3] = { 0.3, 1.0, 0.2 };

		for (int it = 0; it < 200; it++)
		{
			double next[3] = { 0.0, 0.0, 0.0 };

			for (int r = 0; r < 3; r++)
			{
				next[r] = m[r][0] * a[0] + m[r][1] * a[1] + m[r][2] * a[2];
			}

			const double len = sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);

			if (len < 1e-30)
			{
				break;
			}

			for (int r = 0; r < 3; r++)
			{
				a[r] = next[r] / len;
			}
		}

		if (a[1] < 0.0)
		{
			a[0] = -a[0]; a[1] = -a[1]; a[2] = -a[2];
		}

		for (int k = 0; k < 3; k++)
		{
			piece.a[k] = (float)a[k];
		}

		//Two directions across the axis, to measure angles round it by
		double e1[3] = { a[1] * 1.0 - a[2] * 0.0, a[2] * 0.0 - a[0] * 1.0, 0.0 };
		double e1len = sqrt(e1[0] * e1[0] + e1[1] * e1[1] + e1[2] * e1[2]);

		if (e1len < 0.3)
		{
			e1[0] = 0.0; e1[1] = a[2]; e1[2] = -a[1];
			e1len = sqrt(e1[1] * e1[1] + e1[2] * e1[2]);
		}

		for (int k = 0; k < 3; k++)
		{
			e1[k] /= e1len;
		}

		const double e2[3] =
		{
			a[1] * e1[2] - a[2] * e1[1],
			a[2] * e1[0] - a[0] * e1[2],
			a[0] * e1[1] - a[1] * e1[0]
		};

		std::vector<double> h(n), theta(n);
		double lo = 1e30, hi = -1e30, rmin = 1e30, rmax = 0.0;

		for (size_t i = 0; i < n; i++)
		{
			const AuExpKn5::Vertex& v = part.vertices[piece.verts[i]];
			const double d[3] = { v.px - c[0], v.py - c[1], v.pz - c[2] };
			const double along = d[0] * a[0] + d[1] * a[1] + d[2] * a[2];
			const double r[3] = { d[0] - along * a[0], d[1] - along * a[1], d[2] - along * a[2] };
			const double radius = sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);

			h[i] = along;
			theta[i] = atan2(r[0] * e2[0] + r[1] * e2[1] + r[2] * e2[2],
				r[0] * e1[0] + r[1] * e1[1] + r[2] * e1[2]) * 57.29577951308232;

			lo = along < lo ? along : lo;
			hi = along > hi ? along : hi;
			rmin = radius < rmin ? radius : rmin;
			rmax = radius > rmax ? radius : rmax;
		}

		piece.lo = (float)lo;
		piece.hi = (float)hi;
		piece.rmin = (float)rmin;
		piece.rmax = (float)rmax;

		//THE SLICES. 24 across the length; a slice with fewer than three vertices says nothing.
		//Coverage is the circle less its largest empty arc, and the median over the slices is the
		//part's - the closed coils at a spring's ends fill their slices, and should not decide it.
		const int SLICES = 24;
		std::vector<double> covers;

		for (int s = 0; s < SLICES && hi > lo; s++)
		{
			const double from = lo + (hi - lo) * s / SLICES;
			const double to = lo + (hi - lo) * (s + 1) / SLICES;
			std::vector<double> angles;

			for (size_t i = 0; i < n; i++)
			{
				if (h[i] >= from && (h[i] < to || (s == SLICES - 1 && h[i] <= to)))
				{
					angles.push_back(theta[i]);
				}
			}

			if (angles.size() < 3)
			{
				continue;
			}

			std::sort(angles.begin(), angles.end());

			double gap = angles.front() + 360.0 - angles.back();

			for (size_t k = 1; k < angles.size(); k++)
			{
				const double g = angles[k] - angles[k - 1];
				gap = g > gap ? g : gap;
			}

			covers.push_back(360.0 - gap);
		}

		if (!covers.empty())
		{
			std::sort(covers.begin(), covers.end());
			piece.cover = (float)covers[covers.size() / 2];
		}
	}

	//Only the vertices a part's own triangles still use
	void CompactCoilPart(AuExpKn5::MeshPart& part)
	{
		std::vector<int> moved(part.vertices.size(), -1);
		std::vector<AuExpKn5::Vertex> kept;

		for (size_t k = 0; k < part.indices.size(); k++)
		{
			const unsigned short at = part.indices[k];

			if (moved[at] < 0)
			{
				moved[at] = (int)kept.size();
				kept.push_back(part.vertices[at]);
			}

			part.indices[k] = (unsigned short)moved[at];
		}

		part.vertices.swap(kept);
	}
}


void AuExpManager::SplitCoilover(int c, std::vector<AuExpKn5::MeshPart>& swings,
	const float pivot[3])
{
	//The thresholds, each from the measurements above
	const float LONGEST_FIRST = 0.06f;    //a seed is at least this long
	const float UPRIGHT = 0.7f;           //and its axis at least this vertical
	const float BORE = 0.008f;            //and hollow: an inside radius of at least this
	const float HOLLOW = 0.4f;            //and at least this share of its outside radius
	const float HELIX = 240.0f;           //slice coverage below this is a spring
	const float CLEARANCE = 0.015f;       //beyond the spring's radius, still coaxial
	const float CENTRED = 0.5f;           //and a part's own centre within this share of it
	const float SEAT = 0.012f;            //how close to the spring's bottom end its seat is
	const float BELOW = 0.25f;            //how far under the seed the lower eye may be
	const float ABOVE = 0.10f;            //and how far over it the top mount
	const float SHORTEST = 0.10f;         //top to bottom, or it is not worth moving

	std::vector<CoilPiece> pieces;

	for (size_t i = 0; i < swings.size(); i++)
	{
		CoilPieces(swings[i], i, pieces);
	}

	for (size_t p = 0; p < pieces.size(); p++)
	{
		DescribeCoilPiece(swings[pieces[p].part], pieces[p]);
	}

	//THE SEED: the spring if there is one - the widest helix, since it surrounds the rest - and
	//failing that the longest tube
	int spring = -1, tube = -1;

	for (size_t p = 0; p < pieces.size(); p++)
	{
		const CoilPiece& k = pieces[p];
		const float length = k.hi - k.lo;

		if (length < LONGEST_FIRST || k.a[1] < UPRIGHT || k.rmin < BORE || k.rmin < HOLLOW * k.rmax)
		{
			continue;
		}

		if (k.cover < HELIX)
		{
			if (spring < 0 || k.rmax > pieces[spring].rmax)
			{
				spring = (int)p;
			}
		}
		else if (tube < 0 || length > pieces[tube].hi - pieces[tube].lo)
		{
			tube = (int)p;
		}
	}

	const int seed = spring >= 0 ? spring : tube;

	if (seed < 0)
	{
		return;
	}

	const CoilPiece& s = pieces[seed];
	const float reachOut = s.rmax + CLEARANCE;

	//EVERYTHING COAXIAL WITH IT - every vertex, not the centre, so an arm passing close by is not
	//taken for a sleeve
	std::vector<int> group;
	float topH = -1e9f, bottomH = s.lo;

	for (size_t p = 0; p < pieces.size(); p++)
	{
		const CoilPiece& k = pieces[p];
		const AuExpKn5::MeshPart& part = swings[k.part];
		bool inside = true;
		float pieceTop = -1e9f;

		for (size_t i = 0; i < k.verts.size() && inside; i++)
		{
			const AuExpKn5::Vertex& v = part.vertices[k.verts[i]];
			const float d[3] = { v.px - s.c[0], v.py - s.c[1], v.pz - s.c[2] };
			const float along = d[0] * s.a[0] + d[1] * s.a[1] + d[2] * s.a[2];
			const float r[3] = { d[0] - along * s.a[0], d[1] - along * s.a[1], d[2] - along * s.a[2] };

			if (sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) > reachOut
				|| along < s.lo - BELOW || along > s.hi + ABOVE)
			{
				inside = false;
			}

			pieceTop = along > pieceTop ? along : pieceTop;
		}

		//ON the axis, not merely within reach of it. Found on the LXS: a small cast bracket 4 cm
		//off the axis passed the test above vertex by vertex, and being the lowest thing there it
		//set the bottom 9 cm under the real eye - which moved the halfway line down and put the
		//spring perch in the TOP half, so the spring would have lifted off its seat. Every real
		//member measured - eye bushes, bolts, perches, sleeves - has its centre within 0.003 to
		//0.026 m of the axis on springs of 0.036 to 0.061 m radius; the bracket was at 0.041 on
		//a 0.036 spring.
		if (inside && (int)p != seed)
		{
			const float d[3] = { k.c[0] - s.c[0], k.c[1] - s.c[1], k.c[2] - s.c[2] };
			const float along = d[0] * s.a[0] + d[1] * s.a[1] + d[2] * s.a[2];
			const float r[3] = { d[0] - along * s.a[0], d[1] - along * s.a[1], d[2] - along * s.a[2] };

			inside = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) <= CENTRED * s.rmax;
		}

		if (!inside)
		{
			continue;
		}

		group.push_back((int)p);
		topH = pieceTop > topH ? pieceTop : topH;

		//The bottom is the lowest EYE: the lowest part's centre, which for a bush is its pin
		if ((int)p != seed)
		{
			const float d[3] = { k.c[0] - s.c[0], k.c[1] - s.c[1], k.c[2] - s.c[2] };
			const float centreH = d[0] * s.a[0] + d[1] * s.a[1] + d[2] * s.a[2];

			bottomH = centreH < bottomH ? centreH : bottomH;
		}
	}

	if (topH - bottomH < SHORTEST)
	{
		return;
	}

	const float middle = (topH + bottomH) * 0.5f;

	//WHICH NODE EACH TRIANGLE GOES TO: 0 stays on the arm, 1 top, 2 bottom, 3 spring
	std::vector< std::vector<int> > dest(swings.size());

	for (size_t i = 0; i < swings.size(); i++)
	{
		dest[i].assign(swings[i].indices.size() / 3, 0);
	}

	for (size_t g = 0; g < group.size(); g++)
	{
		const CoilPiece& k = pieces[group[g]];
		int to = 0;

		if (group[g] == spring)
		{
			to = 3;
		}
		else
		{
			const float d[3] = { k.c[0] - s.c[0], k.c[1] - s.c[1], k.c[2] - s.c[2] };
			to = (d[0] * s.a[0] + d[1] * s.a[1] + d[2] * s.a[2]) > middle ? 1 : 2;

			//WHAT THE SPRING SITS ON RIDES WITH THE BOTTOM, whatever its centre says. On the GT3
			//and the Da Kar the perch is welded to the damper body - one part, mostly above
			//halfway - and sent to the top it would have stayed put while the spring's bottom
			//end rose off it. A seat is anything that, at the spring's bottom end, reaches out
			//past the coil's mean radius; the damper body inside the spring does not.
			if (spring >= 0 && to == 1)
			{
				const AuExpKn5::MeshPart& part = swings[k.part];
				const float coilR = (s.rmin + s.rmax) * 0.5f;

				for (size_t i = 0; i < k.verts.size(); i++)
				{
					const AuExpKn5::Vertex& v = part.vertices[k.verts[i]];
					const float e[3] = { v.px - s.c[0], v.py - s.c[1], v.pz - s.c[2] };
					const float along = e[0] * s.a[0] + e[1] * s.a[1] + e[2] * s.a[2];
					const float r[3] = { e[0] - along * s.a[0], e[1] - along * s.a[1], e[2] - along * s.a[2] };

					if (fabsf(along - s.lo) < SEAT && sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]) > coilR)
					{
						to = 2;
						break;
					}
				}
			}
		}

		for (size_t t = 0; t < k.tris.size(); t++)
		{
			dest[k.part][k.tris[t] / 3] = to;
		}
	}

	std::vector<AuExpKn5::MeshPart> remaining;

	for (size_t i = 0; i < swings.size(); i++)
	{
		AuExpKn5::MeshPart split[4] = { swings[i], swings[i], swings[i], swings[i] };

		//Named apart from what stays on the arm - one chunk can land in several nodes, and two
		//meshes sharing a name is one more thing for anything that looks meshes up to trip on
		static const char* suffix[4] = { "", "_COILTOP", "_COILBOT", "_SPRING" };

		for (int k = 0; k < 4; k++)
		{
			split[k].indices.clear();
			split[k].name += suffix[k];
		}

		for (size_t t = 0; t + 2 < swings[i].indices.size(); t += 3)
		{
			AuExpKn5::MeshPart& into = split[dest[i][t / 3]];

			into.indices.push_back(swings[i].indices[t]);
			into.indices.push_back(swings[i].indices[t + 1]);
			into.indices.push_back(swings[i].indices[t + 2]);
		}

		std::vector<AuExpKn5::MeshPart>* where[4] =
			{ &remaining, &m_Model.coilTop[c], &m_Model.coilBottom[c], &m_Model.coilSpring[c] };

		for (int k = 0; k < 4; k++)
		{
			if (!split[k].indices.empty())
			{
				CompactCoilPart(split[k]);
				where[k]->push_back(split[k]);
			}
		}
	}

	swings.swap(remaining);

	//THE FRAME: Y up the coilover, Z as near the car's fore-aft line as that allows, X = Y x Z
	float* X = m_Model.coilX[c];
	float* Y = m_Model.coilY[c];
	float* Z = m_Model.coilZ[c];

	for (int k = 0; k < 3; k++)
	{
		Y[k] = s.a[k];
	}

	Z[0] = -Y[2] * Y[0];
	Z[1] = -Y[2] * Y[1];
	Z[2] = 1.0f - Y[2] * Y[2];

	const float zLen = sqrtf(Z[0] * Z[0] + Z[1] * Z[1] + Z[2] * Z[2]);

	for (int k = 0; k < 3; k++)
	{
		Z[k] /= zLen;
	}

	X[0] = Y[1] * Z[2] - Y[2] * Z[1];
	X[1] = Y[2] * Z[0] - Y[0] * Z[2];
	X[2] = Y[0] * Z[1] - Y[1] * Z[0];

	for (int k = 0; k < 3; k++)
	{
		m_Model.coilTopAt[c][k] = s.c[k] + s.a[k] * topH;
		m_Model.coilBottomAt[c][k] = s.c[k] + s.a[k] * bottomH;
		m_Model.coilSpringAt[c][k] = s.c[k] + s.a[k] * s.hi;
	}

	m_Model.coilSpringLength[c] = spring >= 0 ? (s.hi - s.lo) : 0.0f;

	(void)pivot;

	m_CoilCorners++;

	if (spring >= 0)
	{
		m_CoilSprings++;
	}

	const float span = topH - bottomH;

	if (m_CoilLengthMin <= 0.0f || span < m_CoilLengthMin)
	{
		m_CoilLengthMin = span;
	}

	if (span > m_CoilLengthMax)
	{
		m_CoilLengthMax = span;
	}
}


//WHAT OF THE SUSPENSION CAN MOVE WITH THE WHEEL, AND WHAT CANNOT.
//
//Asked 2026-09-22 whether moving suspension is possible. It is - AC drives `CAR_SUSP_xx.ksanim`
//on 71 installed cars, and CSP can turn any node from a script, which is what the parking brake
//already does here. What made it hard was never the animation; it is that Automation hands the
//whole corner over as ONE rigid assembly, and two earlier attempts to hang that assembly on
//SUSP_xx failed for the same reason: SUSP_xx is dragged around by the wheel, so the inboard
//mounts went with it.
//
//MEASURED, ON EVERY INSTALLED EXPORT. Welding the vertices and walking the triangles splits a
//corner into 37 to 42 real components. Their distances from the hub say what they are:
//
//    * everything structural sits within 0.6 m of the hub;
//    * exactly one or two components per corner reach past that, out to 0.71-0.83 m - the
//      anti-roll bar crossing to the other side of the car, and a small bracket at its end;
//    * the assembly's outboard end stops 0.05 to 0.14 m short of the wheel's centre, which is
//      inside the wheel, where the rim hides it.
//
//That last point is what makes this safe: the assembly is not seen to touch the upright, so it
//can swing without a joint being seen to come apart.
//
//So the corner turns as one piece about its own inboard edge, which is what a wishbone does, and
//the anti-roll bar is left on the body because a bar that crosses the car does not swing with one
//wheel. The split is by COMPONENT rather than by chunk, because Automation's chunks are split by
//material and overlap each other in space - one chunk holds eleven components, one of which is
//the bar.
void AuExpManager::SplitSuspensionForTravel()
{
	m_SuspArmParts = 0;
	m_SuspArmCorners = 0;
	m_SuspArmReachMin = 0.0f;
	m_CoilCorners = 0;
	m_CoilSprings = 0;
	m_CoilLengthMin = 0.0f;
	m_CoilLengthMax = 0.0f;

	for (int c = 0; c < 4; c++)
	{
		m_Model.coilTop[c].clear();
		m_Model.coilBottom[c].clear();
		m_Model.coilSpring[c].clear();
	}

	if (!m_Geometry.IsValid())
	{
		return;
	}

	//PAST THIS, A COMPONENT BELONGS TO THE CAR AND NOT TO THE CORNER. 0.6 m, which every
	//measured car agrees with: the structure ends by 0.57 m and the bar starts at 0.78 m.
	const float CROSSES_THE_CAR = 0.6f;

	for (int c = 0; c < 4; c++)
	{
		if (m_Model.susp[c].empty())
		{
			continue;
		}

		const int axle = c < 2 ? 0 : 1;
		const float side = (c == 0 || c == 2) ? 1.0f : -1.0f;

		//THE HUB IN THE SUSPENSION'S OWN SPACE, which is BODY's. The wheel nodes are written at
		//(halfTrack, radius, halfWheelbase) in the car's space, and BODY carries
		//(0, -groundY, bodyShiftZ) - so the hub is that, less BODY's own transform. Getting this
		//wrong by BODY's lift is easy and silent: every distance comes out 18 cm long.
		const float ground = m_Geometry.groundKnown ? m_Geometry.groundY : 0.0f;

		const float hub[3] =
		{
			side * HalfTrack(axle),
			(axle == 0 ? m_Geometry.wheelRadiusFront : m_Geometry.wheelRadiusRear) + ground,
			(axle == 0 ? 1.0f : -1.0f) * m_Geometry.wheelbase * 0.5f - m_Geometry.bodyShiftZ
		};

		std::vector<AuExpKn5::MeshPart> stays;
		std::vector<AuExpKn5::MeshPart> swings;

		for (size_t i = 0; i < m_Model.susp[c].size(); i++)
		{
			const AuExpKn5::MeshPart& part = m_Model.susp[c][i];

			//WELDED BY POSITION FIRST. A hard edge is two vertices at one point, and without
			//welding every crease would split a part in half.
			std::map<long long, int> welded;
			std::vector<int> label(part.vertices.size(), 0);

			for (size_t v = 0; v < part.vertices.size(); v++)
			{
				const long long key =
					(long long)(part.vertices[v].px * 2000.0f + 0.5f) * 40000000LL
					+ (long long)(part.vertices[v].py * 2000.0f + 0.5f) * 20000LL
					+ (long long)(part.vertices[v].pz * 2000.0f + 0.5f);

				std::map<long long, int>::iterator found = welded.find(key);

				if (found == welded.end())
				{
					const int next = (int)welded.size();
					welded[key] = next;
					label[v] = next;
				}
				else
				{
					label[v] = found->second;
				}
			}

			//Then anything sharing a triangle is one component, by union-find
			std::vector<int> parent(welded.size());

			for (size_t k = 0; k < parent.size(); k++)
			{
				parent[k] = (int)k;
			}

			struct Find
			{
				static int Of(std::vector<int>& p, int a)
				{
					while (p[a] != a)
					{
						p[a] = p[p[a]];
						a = p[a];
					}

					return a;
				}
			};

			for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
			{
				const int a = Find::Of(parent, label[part.indices[t]]);
				const int b = Find::Of(parent, label[part.indices[t + 1]]);
				const int d = Find::Of(parent, label[part.indices[t + 2]]);

				parent[a] = b;
				parent[Find::Of(parent, b)] = d;
			}

			//How far each component reaches from the hub decides where it goes
			std::map<int, float> reach;

			for (size_t v = 0; v < part.vertices.size(); v++)
			{
				const int root = Find::Of(parent, label[v]);
				const float dx = part.vertices[v].px - hub[0];
				const float dy = part.vertices[v].py - hub[1];
				const float dz = part.vertices[v].pz - hub[2];
				const float d = sqrtf(dx * dx + dy * dy + dz * dz);

				if (reach.find(root) == reach.end() || d > reach[root])
				{
					reach[root] = d;
				}
			}

			//SPLIT THE TRIANGLES, NOT THE VERTICES. A triangle belongs to one component by
			//construction, so each one goes whole to the side its component is on.
			AuExpKn5::MeshPart moving = part;
			AuExpKn5::MeshPart fixed = part;

			moving.indices.clear();
			fixed.indices.clear();

			for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
			{
				const int root = Find::Of(parent, label[part.indices[t]]);
				const bool crosses = reach[root] > CROSSES_THE_CAR;
				std::vector<unsigned short>& into = crosses ? fixed.indices : moving.indices;

				into.push_back(part.indices[t]);
				into.push_back(part.indices[t + 1]);
				into.push_back(part.indices[t + 2]);
			}

			//AND ONLY THE VERTICES EACH SIDE STILL USES. Both halves start as a copy of the
			//whole chunk, so without this a split chunk ships its vertex buffer twice.
			struct Compact
			{
				static void Only(AuExpKn5::MeshPart& part)
				{
					std::vector<int> moved(part.vertices.size(), -1);
					std::vector<AuExpKn5::Vertex> kept;

					for (size_t k = 0; k < part.indices.size(); k++)
					{
						const unsigned short at = part.indices[k];

						if (moved[at] < 0)
						{
							moved[at] = (int)kept.size();
							kept.push_back(part.vertices[at]);
						}

						part.indices[k] = (unsigned short)moved[at];
					}

					part.vertices.swap(kept);
				}
			};

			if (!moving.indices.empty())
			{
				Compact::Only(moving);
				swings.push_back(moving);
			}

			if (!fixed.indices.empty())
			{
				Compact::Only(fixed);
				stays.push_back(fixed);
			}
		}

		if (swings.empty())
		{
			continue;
		}

		//THE AXIS IS THE CAR'S OWN FORE-AFT LINE, because that is the one a suspension arm
		//turns about - both wishbones of a double wishbone, a MacPherson's lower arm, a
		//trailing arm's bush. The pivot is the assembly's INBOARD edge, which is where those
		//bushes are, at the height the structure sits at there.
		float inboard = 1e9f, outboard = -1e9f;

		for (size_t i = 0; i < swings.size(); i++)
		{
			for (size_t v = 0; v < swings[i].vertices.size(); v++)
			{
				const float x = swings[i].vertices[v].px * side;

				inboard = x < inboard ? x : inboard;
				outboard = x > outboard ? x : outboard;
			}
		}

		//The height and length of the pivot line, averaged over the inboard tenth of the
		//assembly so one stray vertex cannot place it
		const float edge = inboard + (outboard - inboard) * 0.1f;
		double sumY = 0.0, sumZ = 0.0;
		int counted = 0;

		for (size_t i = 0; i < swings.size(); i++)
		{
			for (size_t v = 0; v < swings[i].vertices.size(); v++)
			{
				if (swings[i].vertices[v].px * side <= edge)
				{
					sumY += swings[i].vertices[v].py;
					sumZ += swings[i].vertices[v].pz;
					counted++;
				}
			}
		}

		if (counted == 0)
		{
			continue;
		}

		const float pivot[3] =
		{
			inboard * side, (float)(sumY / counted), (float)(sumZ / counted)
		};

		//HOW FAR THE OUTBOARD EDGE IS FROM THE AXIS, which is what turns a wheel's travel into
		//an angle. Measured across the car rather than as a straight line: the axis runs
		//fore-aft, so only x and y are in the arc.
		const float reachX = outboard - inboard;
		float reachY = 0.0f;

		for (size_t i = 0; i < swings.size(); i++)
		{
			for (size_t v = 0; v < swings[i].vertices.size(); v++)
			{
				if (swings[i].vertices[v].px * side >= outboard - 0.02f)
				{
					reachY = swings[i].vertices[v].py - pivot[1];
				}
			}
		}

		const float reach = sqrtf(reachX * reachX + reachY * reachY);

		//A corner whose assembly has no width has no arc either, and turning it would only
		//spin it on the spot
		if (reach < 0.05f)
		{
			continue;
		}

		//THE COILOVER COMES OUT FIRST, while everything is still in the body's space - see
		//SplitCoilover. What is left is the arm, which swings as before.
		SplitCoilover(c, swings, pivot);

		//REBASED INTO THE NODE, so the node's own turn is the arm's turn
		for (size_t i = 0; i < swings.size(); i++)
		{
			for (size_t v = 0; v < swings[i].vertices.size(); v++)
			{
				swings[i].vertices[v].px -= pivot[0];
				swings[i].vertices[v].py -= pivot[1];
				swings[i].vertices[v].pz -= pivot[2];
			}
		}

		m_Model.susp[c].swap(stays);
		m_Model.suspArm[c].swap(swings);

		for (int k = 0; k < 3; k++)
		{
			m_Model.suspArmPivot[c][k] = pivot[k];
		}

		//Turning about +Z lifts the outboard edge on the left and drops it on the right, so the
		//axis carries the side and the script can turn every corner by a positive angle.
		m_Model.suspArmAxis[c][0] = 0.0f;
		m_Model.suspArmAxis[c][1] = 0.0f;
		m_Model.suspArmAxis[c][2] = side;

		m_Model.suspArmReach[c] = reach;

		m_SuspArmParts += (unsigned int)m_Model.suspArm[c].size();
		m_SuspArmCorners++;

		if (m_SuspArmReachMin <= 0.0f || reach < m_SuspArmReachMin)
		{
			m_SuspArmReachMin = reach;
		}
	}
}



//extension/suspension.lua - the corner assemblies turning with their wheels.
//
//SplitSuspensionForTravel puts each corner's swinging half under a node of its own, at the
//assembly's inboard edge. All that is left is the angle, and the angle is decided by one number:
//how far this wheel has moved relative to the body since the car was loaded.
//
//MEASURED IN THE BODY'S OWN FRAME, not read off a physics channel. `suspensionTravel` exists but
//nothing here knows which way it counts, and a sign guessed wrong moves every arm the wrong way.
//The wheel's world position projected onto the car's own up vector cannot be ambiguous: the wheel
//rises against the body, the arm's outboard end rises with it, and the resting value is whatever
//it was on the first frame.
void AuExpManager::WriteSuspensionScript()
{
	if (m_SuspArmCorners == 0)
	{
		return;
	}

	static const char* nodes[4] = { "SUSPARM_LF", "SUSPARM_RF", "SUSPARM_LR", "SUSPARM_RR" };

	std::string corners;

	for (int c = 0; c < 4; c++)
	{
		if (m_Model.suspArm[c].empty())
		{
			continue;
		}

		std::string coil;

		//THE COILOVER, when SplitCoilover found one: its node names ('' for a half that did
		//not exist), the top mount in the body's space, the bottom eye in the ARM's space -
		//which is where the script carries it from - the fore-aft reference its frame is built
		//round, how far below the top the spring hangs, the spring's length and the resting
		//distance between the two ends.
		if (!m_Model.coilTop[c].empty() || !m_Model.coilBottom[c].empty()
			|| !m_Model.coilSpring[c].empty())
		{
			static const char* sides[4] = { "LF", "RF", "LR", "RR" };
			const float* t = m_Model.coilTopAt[c];
			const float* b = m_Model.coilBottomAt[c];
			const float* p = m_Model.suspArmPivot[c];
			const float* y = m_Model.coilY[c];
			const float* z = m_Model.coilZ[c];
			const float* st = m_Model.coilSpringAt[c];

			const float drop = (t[0] - st[0]) * y[0] + (t[1] - st[1]) * y[1] + (t[2] - st[2]) * y[2];
			const float rest = sqrtf((t[0] - b[0]) * (t[0] - b[0]) + (t[1] - b[1]) * (t[1] - b[1])
				+ (t[2] - b[2]) * (t[2] - b[2]));

			coil = Format(", coil = { top = '%s', bottom = '%s', spring = '%s',\r\n"
				"      t = { %.5f, %.5f, %.5f }, b = { %.5f, %.5f, %.5f }, z = { %.5f, %.5f, %.5f },\r\n"
				"      drop = %.5f, length = %.5f, rest = %.5f }",
				m_Model.coilTop[c].empty() ? "" : (std::string("COILTOP_") + sides[c]).c_str(),
				m_Model.coilBottom[c].empty() ? "" : (std::string("COILBOT_") + sides[c]).c_str(),
				m_Model.coilSpring[c].empty() ? "" : (std::string("SPRING_") + sides[c]).c_str(),
				t[0], t[1], t[2], b[0] - p[0], b[1] - p[1], b[2] - p[2], z[0], z[1], z[2],
				drop, m_Model.coilSpringLength[c], rest);
		}

		corners += Format("  { '%s', %d, %.4f, %.1f%s },\r\n", nodes[c], c,
			m_Model.suspArmReach[c], m_Model.suspArmAxis[c][2], coil.c_str());
	}

	std::string lua =
		"--The suspension turning with the wheels, written by the Automation Assetto Corsa\r\n"
		"--exporter. Re-exporting overwrites it.\r\n"
		"--\r\n"
		"--Each entry is one corner: the node holding that corner's swinging half, which wheel\r\n"
		"--it follows, how far its outboard edge is from the axis in metres, and which way round\r\n"
		"--that corner turns. The node sits ON the axis and starts square with the car, so the\r\n"
		"--angle is the whole of what has to be said.\r\n"
		"\r\n"
		"local CORNERS = {\r\n";

	lua += corners;

	lua +=
		"}\r\n"
		"\r\n"
		"--HOW FAR AN ARM MAY SWING. A suspension that travels further than its own arm is long\r\n"
		"--is a car that has come apart, and asking for the arcsine of more than one is an error\r\n"
		"--rather than a picture. 35 degrees is past anything a road car does.\r\n"
		"local MOST = 0.57\r\n"
		"\r\n"
		"--HOW FAR A SPRING MAY BE SQUEEZED OR STRETCHED, as a share of its own length. Past\r\n"
		"--these a spring has stopped being a picture of one.\r\n"
		"local SQUEEZE, STRETCH = 0.3, 1.7\r\n"
		"\r\n"
		"local function Found(name)\r\n"
		"  if name == nil or name == '' then return nil end \r\n"
		"  local node = ac.findNodes(name)\r\n"
		"  if node ~= nil and #node > 0 then return node end \r\n"
		"  return nil \r\n"
		"end \r\n"
		"\r\n"
		"local parts = {}\r\n"
		"\r\n"
		"for _, corner in ipairs(CORNERS) do \r\n"
		"  local node = Found(corner[1])\r\n"
		"\r\n"
		"  if node ~= nil then \r\n"
		"    local coil = corner.coil\r\n"
		"\r\n"
		"    if coil ~= nil then \r\n"
		"      coil = { top = Found(coil.top), bottom = Found(coil.bottom), spring = Found(coil.spring),\r\n"
		"        t = coil.t, b = coil.b, z = coil.z, drop = coil.drop, length = coil.length,\r\n"
		"        rest = coil.rest }\r\n"
		"    end \r\n"
		"\r\n"
		"    parts[#parts + 1] = { node = node, wheel = corner[2], reach = corner[3],\r\n"
		"      axis = vec3(0, 0, corner[4]), rest = nil, coil = coil }\r\n"
		"  end \r\n"
		"end \r\n"
		"\r\n"
		"--A NODE'S WHOLE MATRIX, relative to BODY: its X, its Y (scaled by s - only the spring is),\r\n"
		"--its Z, and where it stands. Rows in the order the model file keeps them, so the resting\r\n"
		"--pose written here is exactly the one the model was written with.\r\n"
		"local function Place(ref, x, a, z, p, s)\r\n"
		"  if ref == nil then return end \r\n"
		"  ref:getTransformationRaw():set(mat4x4(\r\n"
		"    vec4(x[1], x[2], x[3], 0),\r\n"
		"    vec4(a[1] * s, a[2] * s, a[3] * s, 0),\r\n"
		"    vec4(z[1], z[2], z[3], 0),\r\n"
		"    vec4(p[1], p[2], p[3], 1)))\r\n"
		"end \r\n"
		"\r\n"
		"--THE COILOVER, from where the ARM actually is. The bottom eye is carried by the arm's own\r\n"
		"--matrix, read back after it was turned, so it cannot leave the arm whichever way CSP turns\r\n"
		"--a node. The top stays at its mount; both halves aim along the line between the two ends;\r\n"
		"--the spring hangs from its top and takes up exactly the change in that line's length.\r\n"
		"local function PlaceCoil(arm, coil)\r\n"
		"  local m = arm:getTransformationRaw()\r\n"
		"  if m == nil then return end \r\n"
		"\r\n"
		"  local b, t, z0 = coil.b, coil.t, coil.z\r\n"
		"  local r1, r2, r3, r4 = m.row1, m.row2, m.row3, m.row4\r\n"
		"  local bottom = {\r\n"
		"    b[1] * r1.x + b[2] * r2.x + b[3] * r3.x + r4.x,\r\n"
		"    b[1] * r1.y + b[2] * r2.y + b[3] * r3.y + r4.y,\r\n"
		"    b[1] * r1.z + b[2] * r2.z + b[3] * r3.z + r4.z }\r\n"
		"\r\n"
		"  local a = { t[1] - bottom[1], t[2] - bottom[2], t[3] - bottom[3] }\r\n"
		"  local length = math.sqrt(a[1] * a[1] + a[2] * a[2] + a[3] * a[3])\r\n"
		"  if length < 0.0001 then return end \r\n"
		"  a = { a[1] / length, a[2] / length, a[3] / length }\r\n"
		"\r\n"
		"  local along = z0[1] * a[1] + z0[2] * a[2] + z0[3] * a[3]\r\n"
		"  local z = { z0[1] - a[1] * along, z0[2] - a[2] * along, z0[3] - a[3] * along }\r\n"
		"  local zl = math.sqrt(z[1] * z[1] + z[2] * z[2] + z[3] * z[3])\r\n"
		"  if zl < 0.0001 then return end \r\n"
		"  z = { z[1] / zl, z[2] / zl, z[3] / zl }\r\n"
		"  local x = { a[2] * z[3] - a[3] * z[2], a[3] * z[1] - a[1] * z[3], a[1] * z[2] - a[2] * z[1] }\r\n"
		"\r\n"
		"  Place(coil.top, x, a, z, t, 1)\r\n"
		"  Place(coil.bottom, x, a, z, bottom, 1)\r\n"
		"\r\n"
		"  if coil.spring ~= nil and coil.length > 0 then \r\n"
		"    local s = (coil.length + length - coil.rest) / coil.length\r\n"
		"    if s < SQUEEZE then s = SQUEEZE elseif s > STRETCH then s = STRETCH end \r\n"
		"    local d = coil.drop\r\n"
		"    Place(coil.spring, x, a, z, { t[1] - a[1] * d, t[2] - a[2] * d, t[3] - a[3] * d }, s)\r\n"
		"  end \r\n"
		"end \r\n"
		"\r\n"
		"function script.update(dt)\r\n"
		"  local car = ac.getCar(0)\r\n"
		"\r\n"
		"  if car == nil then return end \r\n"
		"\r\n"
		"  for _, part in ipairs(parts) do \r\n"
		"    local wheel = car.wheels[part.wheel]\r\n"
		"\r\n"
		"    if wheel ~= nil then \r\n"
		"      --The wheel's height IN THE CAR'S OWN FRAME: where it sits along the car's up\r\n"
		"      --vector, measured from the car's origin. Rolling, pitching and the car being on\r\n"
		"      --a slope all move the wheel and the body together and cancel out of this.\r\n"
		"      local along = wheel.position - car.position\r\n"
		"      local height = along.x * car.up.x + along.y * car.up.y + along.z * car.up.z\r\n"
		"\r\n"
		"      if part.rest == nil then part.rest = height end \r\n"
		"\r\n"
		"      local sine = (height - part.rest) / part.reach\r\n"
		"\r\n"
		"      if sine > MOST then sine = MOST elseif sine < -MOST then sine = -MOST end \r\n"
		"\r\n"
		"      --setRotation REPLACES the node's basis rather than adding to it, so a dropped\r\n"
		"      --frame cannot accumulate - the same reason the parking brake sets orientation\r\n"
		"      --rather than rotating.\r\n"
		"      part.node:setRotation(part.axis, math.asin(sine))\r\n"
		"\r\n"
		"      if part.coil ~= nil then PlaceCoil(part.node, part.coil) end \r\n"
		"    end \r\n"
		"  end \r\n"
		"end \r\n";

	WriteExportFile(L"extension/suspension.lua", lua.c_str(), (int)lua.size());
}


//The suspension arms, onto the SUSP_xx dummies.
//
//Kept off the WHEEL_xx nodes deliberately: AC spins those, and a wishbone that turns with
//the tyre is worse than no wishbone at all. The SUSP nodes follow the hub up and down and
//never rotate, which is exactly what this geometry wants.
void AuExpManager::CaptureSuspension(const AuCarExpWheelData& wheelData, bool isFront,
	int leftCorner, int rightCorner)
{
	if (!m_ExportSuspension || !wheelData.SuspensionMesh
		|| wheelData.SuspensionMesh->GetVertexCount() == 0)
	{
		return;
	}

	const size_t firstPart = m_Model.parts.size();

	char prefix[64];
	sprintf_s(prefix, "%s_SUSP", isFront ? "F" : "R");

	CaptureMesh(wheelData.SuspensionMesh, prefix);

	std::vector<AuExpKn5::MeshPart> captured(
		m_Model.parts.begin() + firstPart, m_Model.parts.end());

	m_Model.parts.erase(m_Model.parts.begin() + firstPart, m_Model.parts.end());

	if (captured.empty())
	{
		return;
	}

	m_SuspChunks += (int)captured.size();
	m_SuspMirrorFlag[isFront ? 0 : 1] = wheelData.MirrorSuspensionMesh;

	{
		const int axle = isFront ? 0 : 1;

		memcpy(m_CornerMatrix[axle][1], wheelData.SuspensionMesh->GetTransform(),
			sizeof(float) * 16);

		const AuCarExpVector lo = wheelData.SuspensionMesh->GetMin();
		const AuCarExpVector hi = wheelData.SuspensionMesh->GetMax();

		m_CornerRawMin[axle][1][0] = lo.x * 0.01f;
		m_CornerRawMin[axle][1][1] = lo.y * 0.01f;
		m_CornerRawMin[axle][1][2] = lo.z * 0.01f;
		m_CornerRawMax[axle][1][0] = hi.x * 0.01f;
		m_CornerRawMax[axle][1][1] = hi.y * 0.01f;
		m_CornerRawMax[axle][1][2] = hi.z * 0.01f;

		m_CornerMatrixKnown[axle][1] = true;
	}

	//The suspension is placed exactly the way a fixture is: matrix, then rebase by the body
	//offset, then onto the hub.
	//
	//This was tried and abandoned twice on the evidence of where the meshes landed, which was
	//misleading both times because the hub being subtracted was wrong. The matrices settle it:
	//
	//  front  translation (0, 0.3828, 0.3195), rotation identity
	//  rear   translation (0, 0.3825, -0.1505), rotation identity
	//
	//and the mesh's own bounding box is x -0.584..0, z 0..1.008 on the front - a box about the
	//mesh's OWN origin, not a position on the car. So the vertices are local and the matrix is
	//what puts them on the car, same as everything else.
	//
	//Adding those translations lands the front assembly 3 cm ahead of the front axle and the
	//rear 2 cm behind the rear axle, which is what a suspension centroid should look like.
	//Without them the front sat 29 cm behind its axle.
	TransformCornerMesh(captured, wheelData.SuspensionMesh->GetTransform());

	//One mesh serves both corners, so one side has to be the mirror of the other whatever
	//the flag says. The flag only decides which side is the untouched one.
	const bool mirror[2] = { wheelData.MirrorSuspensionMesh, !wheelData.MirrorSuspensionMesh };
	const int corner[2] = { leftCorner, rightCorner };

	for (int side = 0; side < 2; side++)
	{
		for (size_t c = 0; c < captured.size(); c++)
		{
			AuExpKn5::MeshPart part = captured[c];

			if (mirror[side])
			{
				//Same trap as the rims: mirroring flips handedness, so the winding has to
				//be reversed with it or the arms render inside out.
				for (size_t v = 0; v < part.vertices.size(); v++)
				{
					part.vertices[v].px = -part.vertices[v].px;
					part.vertices[v].nx = -part.vertices[v].nx;
					part.vertices[v].tx = -part.vertices[v].tx;
				}

				for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
				{
					const unsigned short swap = part.indices[t + 1];
					part.indices[t + 1] = part.indices[t + 2];
					part.indices[t + 2] = swap;
				}
			}

			//Same again: one assembly is captured per axle and copied to both sides, so
			//without the corner both F_SUSP_0s are called F_SUSP_0. This was the larger
			//half of the problem - 14 duplicated names on a car without suspension meshes,
			//31 on one with them.
			part.name += "_";
			part.name += CornerTag(corner[side]);

			m_Model.susp[corner[side]].push_back(part);
		}
	}
}


//Turns one of Automation's meshes into kn5 chunks.
//
//Automation hands over a single vertex buffer plus several index buffers into it, each
//with its own material - which is exactly kn5's one-node-per-material shape. The catch
//is that kn5 indices are 16 bit while Automation's are 32, so each chunk gets a remapped
//copy of only the vertices it actually references. A chunk that still needs more than
//65536 of them is split.
void AuExpManager::CaptureMesh(const AuCarExpMesh* mesh, const char* namePrefix)
{
	if (!mesh || mesh->GetVertexCount() == 0)
	{
		return;
	}

	const AuCarExpVertex* source = mesh->GetVertexBuffer();

	if (!source)
	{
		return;
	}

	const unsigned int sourceCount = mesh->GetVertexCount();

	//Automation works in centimetres, AC in metres - the same conversion the bounding box
	//needed, and the reason a first placeholder came out 341 metres long
	const float SCALE = 0.01f;

	//Placement, and the part that took three tries to pin down.
	//
	//Every mesh carries a matrix, and every matrix puts its mesh into ONE common space.
	//The body's is a pure 0.212 m lift in Y, and once applied its roof lands at 1.340
	//against the preview box's 1.34117 - so that common space is the ground-datum one.
	//
	//The catch is that the body's vertices are usable as they come, and the whole ground
	//correction was calibrated on them in that raw state. Applying the body's own matrix
	//as well stood the car a third of a metre up; applying nothing to fixtures piled all
	//142 of them at the middle of the car, since a fixture really is modelled about its
	//own origin.
	//
	//So fixtures are placed and then REBASED by the body's matrix, which lands everything
	//back in the body's raw space where the ground correction already works.
	const float* xform = mesh->GetTransform();

	for (unsigned int b = 0; b < mesh->GetIndexBufferCount(); b++)
	{
		const int* indices = mesh->GetIndexBuffer(b);
		const unsigned int indexCount = mesh->GetIndexCount(b);

		if (!indices || indexCount < 3)
		{
			continue;
		}

		const AuCarExpMaterial* material = mesh->GetMaterial(b);

		//Materials are shared between chunks, so each distinct one is registered once
		int materialIndex = 0;
		std::string materialName = "material";

		if (material && material->GetName())
		{
			materialName = ToUtf8(material->GetName());
		}

		if (materialName.empty())
		{
			materialName = "material";
		}

		bool found = false;

		//Matched on the textures as well as the name. Every letter of a decal shares one
		//material NAME while carrying its own glyph texture, so keying on the name alone
		//collapsed them into a single material and every letter drew the same glyph -
		//"bbbbb" where the car says "bweb".
		const AuCarExpTextureData& matchOpacity = material
			? material->GetOpacityMapData() : AuCarExpTextureData();

		const AuCarExpTexture* matchOpacityTexture = matchOpacity.GetTextureFinal();
		const int matchStamp = material ? material->GetStampMapIndex() : -1;

		//The DIFFUSE texture has to be part of the key too. Each letter of a decal is its
		//own material carrying its own glyph, but they share a name and can share an
		//opacity mask - so keying on those alone merged them and every letter inherited
		//the first one's glyph. The door read "bbbbb" where the car says "bweb".
		const AuCarExpTexture* matchNormalTexture = material
			? material->GetNormalMapData().GetTextureFinal() : nullptr;

		//The weave is keyed separately - it is a detail normal, not this one. Kept in the
		//key all the same, or two materials alike in everything but their weave collapse.
		const AuCarExpTexture* matchWeaveTexture = material
			? material->GetClearCoatBottomNormalMapData().GetTextureFinal() : nullptr;

		//Must apply the SAME secondary fallback the stored value does. Without it a carbon
		//fibre material - primary map absent, weave in the secondary - stores the secondary
		//and matches against the primary, so it never finds itself and registers a fresh
		//material for every chunk it appears in.
		const AuCarExpTexture* matchDiffuseTexture = material
			? material->GetDiffuseMapData().GetTextureFinal() : nullptr;

		if (material && !matchDiffuseTexture)
		{
			const AuCarExpTexture* second =
				material->GetSecondaryDiffuseMapData().GetTextureFinal();

			if (second && second->GetFormat() == AuCarExpPixelFormat_BC4)
			{
				matchDiffuseTexture = second;
			}
		}

		//THE LIGHT FUNCTION IS PART OF A MATERIAL'S IDENTITY, and leaving it out of this key
		//is what made Automation's lamp data look like nonsense for weeks.
		//
		//Automation hands over a SEPARATE material instance per fixture slot, and each one
		//carries its own AuCarExpLightType. Several of them share a NAME - FixtureBulb_Light_001
		//is the generic bulb and a car uses it in the headlights, the brake lights and the
		//indicators - and they are otherwise identical: same tint, same textures, same stamp.
		//Without the light type in this key they collapsed onto whichever instance registered
		//FIRST, and every mesh that matched inherited that one's function. A headlight bulb
		//became a brake light because a brake bulb happened to be seen first.
		//
		//That is the whole of the "the material light type is junk" finding. It was never junk.
		//It is correct per instance, and this loop was destroying it.
		//
		//CONFIRMED AGAINST BEAMNG'S OWN EXPORT, which is the same SDK and the same car library.
		//Camshaft never merges these - his jbeam carries material_26_fixturebulb_light_001,
		//material_28_... and material_47_... as three separate materials, and
		//material_38_fixturebulb_light_007 / material_39_... as a signal_R and a signal_L split
		//out of ONE source material. One material per instance, each with its own function.
		//
		//Colliding NAMES are not a problem: Kn5Writer already makes every material name unique
		//before writing, because AC keys materials by name.
		const int matchLightType = (material && material->GetLightType() != AuCarExpLightType_None)
			? (int)material->GetLightType() : -1;

		const unsigned int matchLightColour = material ? material->GetLightColour() : 0;

		for (size_t m = 0; m < m_Model.materials.size(); m++)
		{
			//The TINT belongs in this key too. Without it, two materials alike in every
			//other way but painted differently collapse into one and the first colour
			//wins - which is how a mirror meant to be black came out cyan, merged into
			//another M_Carpaint that happened to be registered first.
			const unsigned int matchTint = material ? material->GetTint() : 0;

			if (m_Model.materials[m].name == materialName
				&& m_Model.materials[m].opacityTexture == matchOpacityTexture
				&& m_Model.materials[m].diffuseTexture == matchDiffuseTexture
				&& m_Model.materials[m].normalTexture == matchNormalTexture
				&& m_Model.materials[m].rawTint == matchTint
				&& m_Model.materials[m].weaveTexture == matchWeaveTexture
				&& m_Model.materials[m].stampChannel == matchStamp
				&& m_Model.materials[m].lightType == matchLightType
				&& m_Model.materials[m].lightColour == matchLightColour)
			{
				materialIndex = (int)m;
				found = true;
				break;
			}
		}

		if (!found)
		{
			AuExpKn5::Material entry;
			entry.name = materialName;

			//The tint is the paint colour Automation shows in its own preview
			if (material)
			{
				const unsigned int tint = material->GetTint();

				entry.r = (unsigned char)((tint >> 16) & 0xFF);
				entry.g = (unsigned char)((tint >> 8) & 0xFF);
				entry.b = (unsigned char)(tint & 0xFF);

				//Automation labels its own glass, so there is no need to go guessing at
				//material names. Without this the windscreen exports as a solid panel and
				//you cannot see out of the car at all.
				//ClearGlass alone is not enough. Automation also types transparent DECALS
				//that way - seat stitching, the interior logos - and they carry an opacity
				//map where a window does not. Treating those as glass gave them a blended
				//reflective shader and turned the seat into a pane of glass.
				entry.transparent =
					material->GetMaterialType() == AuCarExpMaterialType_ClearGlass
					&& material->GetOpacityMapData().GetTextureFinal() == nullptr;

				//Cutouts arrive as an opacity map plus an alpha-test flag, not as holes in
				//the geometry. Keeping the texture POINTER rather than its pixels is
				//deliberate - Automation fills those on worker threads and they are not
				//complete until EndExport, which is the same reason the preview image is
				//held rather than written when it arrives.
				entry.alphaTest = material->GetAlphaTestEnabled();
				entry.alphaRef = material->GetAlphaCutoff();

				const AuCarExpTextureData& opacity = material->GetOpacityMapData();

				entry.opacityTexture = opacity.GetTextureFinal();
				entry.opacityChannel = opacity.MaskChannel;
				entry.opacityMultiplier = opacity.Multiplier;

				//The stamp map is the mechanism that actually cuts a grill open. Automation
				//keeps one texture per car with a layer in each of its R, G, B and A
				//channels, and this material's layer index selects which.
				entry.stamped = material->IsStamped();
				entry.stampChannel = material->GetStampMapIndex();
				entry.stampPriority = material->StampMapHasPriority();

				entry.diffuseLerp = material->GetDiffuseTextureToColourLerp();
				entry.rawTint = material->GetTint();
				entry.secondaryTint = material->GetSecondaryTint();
				entry.emissiveTint = material->GetEmmissiveTint();
				entry.emissiveMultiplier = material->GetEmmissiveMultiplier();

				//THE PAINT'S OWN GLOSS, per material and with no matching involved. The script
				//carries each paint's `Base Shininess` keyed by colour, which is the only route
				//to the paints a material does not describe; this is the material saying it
				//itself, so it wins where it is there. It is zero on anything that is not clear
				//coated, and the geometry report prints it either way.
				entry.clearCoat = material->GetClearCoatRoughness();
				entry.isPaint = material->IsPaint();

				//AUTOMATION'S OWN LAMP CLASSIFICATION. Head, tail, brake, indicator left and
				//right, reverse, running - or None for anything that is not a lamp.
				{
					const AuCarExpLightType lit = material->GetLightType();

					entry.lightType = (lit == AuCarExpLightType_None) ? -1 : (int)lit;
					entry.lightColour = material->GetLightColour();
				}
				entry.isBodyPaint = material->IsMainBodyMaterial();

				//The SECOND diffuse map stands in when there is no first one. Carbon fibre
				//is the case that matters: MI_CarbonFiber has no primary map at all and
				//keeps its weave in the secondary, so reading only the primary left every
				//carbon panel a flat grey swatch.
				entry.diffuseTexture = material->GetDiffuseMapData().GetTextureFinal();

				//Only a SINGLE CHANNEL secondary map stands in for a missing primary.
				//
				//A BC4 secondary is unambiguously a pattern to modulate the tint with, and
				//carbon fibre - whose weave lives there and nowhere else - comes out right.
				//A three channel secondary is something else that Automation composites in
				//a way AC has no equivalent for: on aluminium and chrome it is a mottled
				//stone-like layer, and using it as the colour turned a smooth silver wheel
				//into granite. Those materials are correct as their flat tint.
				if (!entry.diffuseTexture)
				{
					const AuCarExpTexture* second =
						material->GetSecondaryDiffuseMapData().GetTextureFinal();

					if (second && second->GetFormat() == AuCarExpPixelFormat_BC4)
					{
						entry.diffuseTexture = second;

						//One channel says HOW MUCH of the tint survives, so it multiplies.
						//Normalising it against its own mean instead - which is right for a
						//grain sitting over a colour - made carbon half again too bright and
						//it read as pale grey where it should be almost black.
						entry.diffuseIsMask = true;
					}
				}

				entry.normalTexture = material->GetNormalMapData().GetTextureFinal();

				//AND HOW STRONG AUTOMATION DRAWS IT - BeamNG's normalMapStrength, the same number.
				//Leather 0.4, machined metal 0.2, a lamp lens 0.1; it went out at full strength
				//everywhere, so leather came through two and a half times as deep as Automation
				//shows it. Zero is Automation switching the map off (chrome, anodised metal), and
				//then there is no map at all.
				entry.normalStrength = material->GetNormalMapData().Multiplier;

				if (entry.normalTexture != nullptr && entry.normalStrength <= 0.001f)
				{
					entry.normalTexture = nullptr;
				}

				//AUTOMATION'S OWN ROUGHNESS, METALNESS AND SPECULAR - see Material.autoRough. The
				//writer turns these into AC's specular and exponent wherever Automation actually
				//authored them, instead of guessing them from the material's name.
				{
					const AuCarExpTextureData& rough = material->GetRoughnessMapData();

					entry.autoRough = rough.Multiplier;
					entry.roughTextured = rough.GetTextureFinal() != nullptr;
					entry.autoMetal = material->GetMetallicMapData().Multiplier;
					entry.autoSpec = material->GetSpecularMapData().Multiplier;

					//And the maps themselves, with their channels - the writer reads them
					entry.roughTexture = rough.GetTextureFinal();
					entry.roughChannel = (int)rough.MaskChannel;

					const AuCarExpTextureData& metal = material->GetMetallicMapData();

					entry.metalTexture = metal.GetTextureFinal();
					entry.metalChannel = (int)metal.MaskChannel;

					const AuCarExpTextureData& ao = material->GetAmbientOcclusionMapData();

					entry.aoTexture = ao.GetTextureFinal();
					entry.aoChannel = (int)ao.MaskChannel;
					entry.aoMultiplier = ao.Multiplier;
				}

				//CARBON'S WEAVE LIVES IN THE CLEAR COAT'S NORMAL MAP.
				//
				//Carbon exported as a smooth grey gradient for a long time and its colour was
				//searched over and over for a weave that was never in it. It is not colour at
				//all - it is relief, which is what carbon actually is - and it arrives in the
				//clear coat bottom normal slot, one of four the exporter never read.
				//
				//ccNM appears on every carbon material and on no other: chrome, anodised and
				//machined metal all carry an ordinary nm and none of them has this. 512
				//square is the shape of a weave rather than of artwork.
				//
				//Kept apart from normalTexture on purpose. It is a TILED DETAIL normal - the
				//cars that do carbon properly tile it a thousand times over and leave the
				//base normal deliberately flat - and on this path txNormal also carries the
				//cutout mask, which must not be competed for.
				entry.weaveTexture =
					material->GetClearCoatBottomNormalMapData().GetTextureFinal();
				entry.twoSided = material->IsTwoSided() && m_ExportTwoSided;

				//Just a note for the report - nothing reads these yet
				entry.otherMaps[0] = 0;

				//DETAIL IS ON THE END FOR A REASON. The carbon's primary diffuse turned out to
				//be a smooth black-to-grey GRADIENT rather than a weave - rendered as a 256
				//pixel crop it is a plain ramp - so whatever carries the weave is a map this
				//exporter has never read. Kunos put carbon weave in exactly this slot
				//(INT_Carbonio_volante: useDetail=1, detailUVMultiplier=300), so if Automation
				//supplies one it is almost certainly the answer. Sizes are printed too,
				//because a detail map is small and tiled where a diffuse is large and not.
				//ALL THIRTEEN, not the seven that were being read.
				//
				//A map this never probes is indistinguishable in the report from a map that
				//does not exist - which is exactly how every BC5 normal map went missing in
				//silence. Two cars here report identically as "one normal map and nothing
				//else"; one has its sidewall lettering embossed in that map and the other's
				//is flat, yet both show lettering in Automation. Whatever carries it on the
				//second car is in a slot nobody has looked at, so look at all of them.
				const AuCarExpTexture* otherTex[11] =
				{
					material->GetNormalMapData().GetTextureFinal(),
					material->GetSpecularMapData().GetTextureFinal(),
					material->GetMetallicMapData().GetTextureFinal(),
					material->GetRoughnessMapData().GetTextureFinal(),
					material->GetSecondaryDiffuseMapData().GetTextureFinal(),
					material->GetDetailMapData().GetTextureFinal(),
					material->GetDetailNormalMapData().GetTextureFinal(),
					material->GetEmmissiveMapData().GetTextureFinal(),
					material->GetClearCoatMapData().GetTextureFinal(),
					material->GetClearCoatBottomNormalMapData().GetTextureFinal(),
					material->GetAmbientOcclusionMapData().GetTextureFinal()
				};

				const char* otherName[11] = { "nm", "spec", "metal", "rough", "diff2",
					"DETAIL", "detailNM", "EMISSIVE", "CLEARCOAT", "ccNM", "AO" };

				//The normal map's format, because a format we cannot read is indistinguishable
				//from no map at all in the line below - and that is exactly what happened
				//The format of the normal map ACTUALLY USED, which is not always slot 0:
				//carbon has no normal map of its own and takes the clear coat's instead. A
				//format the writer cannot decode looks exactly like no map at all once it
				//reaches the model, which is how every BC5 normal map went missing in
				//silence, so the one that matters is the one that gets written.
				if (entry.normalTexture)
				{
					char fmt[32];
					sprintf_s(fmt, "nm=fmt%d%s ", (int)entry.normalTexture->GetFormat(),
						otherTex[0] ? "" : "(fromCC)");
					strncat_s(entry.otherMaps, fmt, _TRUNCATE);
				}

				for (int t = 0; t < 11; t++)
				{
					if (!otherTex[t])
					{
						continue;
					}

					char one[48];

					//The two detail slots get their size as well - that is what says whether
					//a map is a tiled swatch or a whole-body texture
					if (t >= 5)
					{
						sprintf_s(one, "%s%s(%dx%d)", entry.otherMaps[0] ? "," : "",
							otherName[t], (int)otherTex[t]->GetWidth(),
							(int)otherTex[t]->GetHeight());
					}
					else
					{
						sprintf_s(one, "%s%s", entry.otherMaps[0] ? "," : "", otherName[t]);
					}

					//BOUNDED, NOT FATAL. This is a REPORT string, and strcat_s does not truncate on overflow -
					//it invokes the invalid-parameter handler and terminates the process. An
					//export has already been lost that way, to a shade class one letter too
					//long for its buffer. Eleven appends of a 48-byte piece into 256 bytes is
					//reachable, and losing a whole export to a truncated diagnostic would be
					//an absurd trade.
					strncat_s(entry.otherMaps, one, _TRUNCATE);
				}

				if (!entry.otherMaps[0])
				{
					strcpy_s(entry.otherMaps, "-");
				}

				//AND THE SCALAR BESIDE EVERY SLOT, whenever it is not 1 - it exists with or
				//without a texture. Found 2026-09-26: a modded block that glows white in
				//Automation arrived with emissive tint 000000 and no emissive texture, so if
				//its strength is carried anywhere through this SDK it is in one of these.
				{
					const AuCarExpTextureData* slot[13] =
					{
						&material->GetDiffuseMapData(), &material->GetSecondaryDiffuseMapData(),
						&material->GetNormalMapData(), &material->GetSpecularMapData(),
						&material->GetMetallicMapData(), &material->GetRoughnessMapData(),
						&material->GetOpacityMapData(), &material->GetEmmissiveMapData(),
						&material->GetAmbientOcclusionMapData(), &material->GetClearCoatMapData(),
						&material->GetClearCoatBottomNormalMapData(), &material->GetDetailMapData(),
						&material->GetDetailNormalMapData()
					};

					const char* slotName[13] = { "diff", "diff2", "nm", "spec", "metal", "rough",
						"opacity", "EMIS", "AO", "cc", "ccNM", "detail", "detailNM" };

					for (int s = 0; s < 13; s++)
					{
						const float x = slot[s]->Multiplier;

						if (x != 1.0f)
						{
							char one[48];
							_snprintf_s(one, _TRUNCATE, " x%s=%g", slotName[s], x);
							strncat_s(entry.otherMaps, one, _TRUNCATE);
						}
					}

					//The light fields too: a material Automation treats as a lamp says so here
					if (material->GetLightType() != AuCarExpLightType_None)
					{
						char one[48];
						_snprintf_s(one, _TRUNCATE, " light%d=%08X", (int)material->GetLightType(),
							material->GetLightColour());
						strncat_s(entry.otherMaps, one, _TRUNCATE);
					}
				}

				//A material with either map needs testing, or the hole just fills in
				if (entry.opacityTexture != nullptr || entry.stamped)
				{
					entry.alphaTest = true;
				}
			}

			materialIndex = (int)m_Model.materials.size();
			m_Model.materials.push_back(entry);
		}

		//BeginExport asks for PreScaleUVs, so Automation has already folded these into the
		//vertex UVs and cleared them to 1 and 0. Applying them is then a no-op, and it is
		//kept only so the capture still works if that flag is ever dropped.
		const AuCarExpVector2 uvOffset = mesh->GetUVOffset(b);
		const AuCarExpVector2 uvScale = mesh->GetUVScale(b);

		//Remap this chunk's indices onto a vertex list of its own
		std::vector<int> remap;
		remap.assign(sourceCount, -1);

		//Vertices that are byte-for-byte identical get ONE copy between them.
		//
		//Automation's buffers repeat themselves heavily. On the first car through here a
		//single rim arrived as 43,400 vertices holding just 15,054 distinct combinations of
		//position, normal and UV - 65% of it exact duplicates. remap alone cannot see that,
		//because it is keyed by the SOURCE index and two different source indices holding
		//identical data are two different keys.
		//
		//The comparison is on the raw bytes, so this is lossless: a welded vertex renders
		//exactly as the ones it replaced. Triangles are untouched - what drops is vertex
		//memory, file size, and the number of times the vertex shader runs.
		std::map<std::string, int> weld;

		auto vertexKey = [](const AuExpKn5::Vertex& v)
		{
			return std::string(reinterpret_cast<const char*>(&v), sizeof(AuExpKn5::Vertex));
		};

		//Two triangles in the same place, shaded the same way, are one triangle.
		//
		//Automation's RIM meshes carry every face twice: 22,100 of one rim's 45,000 triangles
		//share all three positions with another, same winding, no back faces. Measured across
		//the whole car this is EXCLUSIVELY the rims - body, fixtures, interior, tyres, brakes
		//and suspension all came back at exactly zero - and it is 48.5% of the rim triangles,
		//12.4% of the entire car.
		//
		//The pairs match on UVs 100% of the time and on normals 96.9%, differing only in the
		//tangent, which is why welding could not see them: different tangents keep the
		//vertices apart, so the triangles end up with different indices despite being the
		//same surface. Coincident faces cannot both be seen anyway - one wins the depth test
		//arbitrarily - so the second is pure cost.
		//
		//The key deliberately includes the NORMALS. The 3% of pairs whose normals differ are
		//left alone, because dropping one of those would change how that patch shades.
		std::map<std::string, int> shading;
		std::set<std::string> faces;

		auto shadingId = [&shading](const AuExpKn5::Vertex& v)
		{
			//Position, normal and both UV sets - everything that decides how a vertex looks,
			//except the tangent - ROUNDED before comparing.
			//
			//The first version compared raw float bytes and caught only a fifth of the
			//duplicate faces. Automation's two copies are not bit-identical: they are the
			//same surface computed twice, so the last few bits of a position or a normal
			//disagree. An exact comparison calls 0.7071068 and 0.7071067 different surfaces.
			//
			//Ten microns on a position and a thousandth on a normal are far below anything
			//that can be seen, and well inside the difference between two genuinely distinct
			//surfaces on a wheel.
			int q[10];

			q[0] = (int)lround(v.px * 100000.0);
			q[1] = (int)lround(v.py * 100000.0);
			q[2] = (int)lround(v.pz * 100000.0);

			q[3] = (int)lround(v.nx * 1000.0);
			q[4] = (int)lround(v.ny * 1000.0);
			q[5] = (int)lround(v.nz * 1000.0);

			q[6] = (int)lround(v.u * 100000.0);
			q[7] = (int)lround(v.v * 100000.0);
			q[8] = (int)lround(v.u1 * 100000.0);
			q[9] = (int)lround(v.v1 * 100000.0);

			const std::string key(reinterpret_cast<const char*>(q), sizeof(q));

			std::map<std::string, int>::const_iterator hit = shading.find(key);

			if (hit != shading.end())
			{
				return hit->second;
			}

			const int id = (int)shading.size();
			shading[key] = id;
			return id;
		};

		AuExpKn5::MeshPart part;
		part.material = materialIndex;
		part.transparent = m_Model.materials[materialIndex].transparent;

		//No fixed buffer - see Format. A fixture prefix is already up to 94 characters,
		//and this appends one or two more numbers to it.
		const std::string baseName = Format("%s_%u", namePrefix ? namePrefix : "PART",
			(unsigned int)b);
		part.name = baseName;

		for (unsigned int i = 0; i + 2 < indexCount; i += 3)
		{
			//Automation's winding already matches kn5's anticlockwise-from-the-normal
			//rule. A first version swapped the last two corners on the assumption it did
			//not, and the whole body rendered inside-out.
			//
			//Mirrored parts are handled after the chunk is built, by measuring it - see
			//FixWinding below - rather than by trusting a flag.
			const int triangle[3] = { indices[i], indices[i + 1], indices[i + 2] };

			//A triangle that would push this chunk past the 16 bit limit starts a new one
			if (part.vertices.size() + 3 > 65000)
			{
				m_Model.parts.push_back(part);

				part.vertices.clear();
				part.indices.clear();
				remap.assign(sourceCount, -1);

				//A new chunk indexes from zero again, so the weld table starts over with it
				weld.clear();
				shading.clear();
				faces.clear();

				part.name = Format("%s_%u", baseName.c_str(),
					(unsigned int)m_Model.parts.size());
			}

			for (int c = 0; c < 3; c++)
			{
				const int index = triangle[c];

				if (index < 0 || (unsigned int)index >= sourceCount)
				{
					continue;
				}

				if (remap[index] < 0)
				{
					const AuCarExpVertex& v = source[index];

					AuExpKn5::Vertex out;

					float px = v.Position.x, py = v.Position.y, pz = v.Position.z;
					float nx = v.Normal.x, ny = v.Normal.y, nz = v.Normal.z;

					out.px = px * SCALE;
					out.py = py * SCALE;
					out.pz = pz * SCALE;

					out.nx = nx;
					out.ny = ny;
					out.nz = nz;

					//Both UV sets travel to the writer, which picks one per material once
					//it can see whether the diffuse alpha holds anything
					out.u = v.UVcoords0.x * uvScale.x + uvOffset.x;
					out.v = v.UVcoords0.y * uvScale.y + uvOffset.y;

					out.u1 = v.UVcoords1.x;
					out.v1 = v.UVcoords1.y;

					out.tx = v.Tangent.x;
					out.ty = v.Tangent.y;
					out.tz = v.Tangent.z;

					//An identical vertex already in this chunk is reused rather than added
					const std::string key = vertexKey(out);

					std::map<std::string, int>::const_iterator hit = weld.find(key);

					if (hit != weld.end())
					{
						remap[index] = hit->second;
					}
					else
					{
						remap[index] = (int)part.vertices.size();
						weld[key] = remap[index];
						part.vertices.push_back(out);
					}
				}

				part.indices.push_back((unsigned short)remap[index]);
			}

			//Now the triangle exists, ask whether one just like it is already here. Rotated
			//to start at the lowest id so the same face written from a different corner still
			//matches, but NOT sorted - reversing the order is a back face and must survive.
			if (part.indices.size() >= 3)
			{
				const size_t base = part.indices.size() - 3;

				int id[3];

				for (int c = 0; c < 3; c++)
				{
					id[c] = shadingId(part.vertices[part.indices[base + c]]);
				}

				int start = 0;

				if (id[1] < id[start]) start = 1;
				if (id[2] < id[start]) start = 2;

				char faceKey[sizeof(int) * 3];
				const int ordered[3] = { id[start], id[(start + 1) % 3], id[(start + 2) % 3] };
				memcpy(faceKey, ordered, sizeof(faceKey));

				const std::string key(faceKey, sizeof(faceKey));

				if (faces.find(key) != faces.end())
				{
					part.indices.resize(base);
					m_CoincidentDropped++;
				}
				else
				{
					faces.insert(key);
				}
			}
		}

		if (!part.indices.empty())
		{
			FixWinding(part);

			m_Model.parts.push_back(part);
		}
	}

	//Record what actually arrived, so the vertical datum is a measurement rather than an
	//assumption.
	//
	//Only ever from the BODY. Fixtures come through here too now, and letting one of them
	//set the datum would put the ride height, the inertia box and the collider all on the
	//bounds of a wing mirror. These bounds are also the mesh's own local ones, which is
	//fine for the body because its placement matrix is identity and wrong for anything
	//that is actually placed.
	const AuCarExpVector meshMin = mesh->GetMin();
	const AuCarExpVector meshMax = mesh->GetMax();

	const bool isBody = namePrefix && strncmp(namePrefix, "BODY", 4) == 0;

	//The body's matrix is what everything else is rebased by, so keep its translation.
	//Read from whichever corner holds it, the same way Place does.
	if (isBody)
	{
		const bool rowVector =
			(fabsf(xform[3]) + fabsf(xform[7]) + fabsf(xform[11])) <=
			(fabsf(xform[12]) + fabsf(xform[13]) + fabsf(xform[14]));

		m_BodyOffsetX = rowVector ? xform[12] : xform[3];
		m_BodyOffsetY = rowVector ? xform[13] : xform[7];
		m_BodyOffsetZ = rowVector ? xform[14] : xform[11];

		//Keep the rest of it for the report. Only the translation is used, and that is a
		//claim about the other nine numbers, so the report has to be able to check it.
		memcpy(m_BodyMatrix, xform, sizeof(m_BodyMatrix));

		m_BodyMatrixKnown = true;
		m_BodyMeshCount++;

		//UNDO THE WHOLE PLACEMENT, NOT JUST THE TRANSLATION.
		//
		//Everything placed by a matrix - fixtures, suspension - is brought back to the body's
		//frame by subtracting the translation above. That is only the inverse of the body's
		//placement if the placement is a pure translation. Build the inverse of the rest of
		//it here, once, so the fixtures come back the whole way.
		//
		//The matrix arrives in whichever convention the translation test just settled: with
		//the translation along the bottom the 3x3 is read as-is, otherwise it is transposed.
		float R[9];

		for (int r = 0; r < 3; r++)
		{
			for (int c = 0; c < 3; c++)
			{
				R[r * 3 + c] = rowVector ? xform[r * 4 + c] : xform[c * 4 + r];
			}
		}

		m_BodyRotWorst = 0.0f;

		for (int r = 0; r < 3; r++)
		{
			for (int c = 0; c < 3; c++)
			{
				const float off = fabsf(R[r * 3 + c] - ((r == c) ? 1.0f : 0.0f));

				if (off > m_BodyRotWorst)
				{
					m_BodyRotWorst = off;
				}
			}
		}

		const float det =
			  R[0] * (R[4] * R[8] - R[5] * R[7])
			- R[1] * (R[3] * R[8] - R[5] * R[6])
			+ R[2] * (R[3] * R[7] - R[4] * R[6]);

		//A degenerate matrix would send the whole car to the origin, so leave the identity
		//in place and let the report say the 3x3 was not the identity. Better a known offset
		//than a collapsed model.
		if (fabsf(det) > 1e-9f)
		{
			const float k = 1.0f / det;

			m_BodyInv[0] = (R[4] * R[8] - R[5] * R[7]) * k;
			m_BodyInv[1] = (R[2] * R[7] - R[1] * R[8]) * k;
			m_BodyInv[2] = (R[1] * R[5] - R[2] * R[4]) * k;
			m_BodyInv[3] = (R[5] * R[6] - R[3] * R[8]) * k;
			m_BodyInv[4] = (R[0] * R[8] - R[2] * R[6]) * k;
			m_BodyInv[5] = (R[2] * R[3] - R[0] * R[5]) * k;
			m_BodyInv[6] = (R[3] * R[7] - R[4] * R[6]) * k;
			m_BodyInv[7] = (R[1] * R[6] - R[0] * R[7]) * k;
			m_BodyInv[8] = (R[0] * R[4] - R[1] * R[3]) * k;

			//Points come back through the inverse, so normals come back through the
			//transpose of the forward matrix. For a rotation the two are the same thing.
			for (int r = 0; r < 3; r++)
			{
				for (int c = 0; c < 3; c++)
				{
					m_BodyNrm[r * 3 + c] = R[c * 3 + r];
				}
			}

			m_BodyRotated = m_BodyRotWorst > 0.0001f;
		}
	}

	if (isBody && !m_ModelMeasured)
	{
		m_ModelMinY = meshMin.y * SCALE;
		m_ModelMaxY = meshMax.y * SCALE;
		m_ModelMinZ = meshMin.z * SCALE;
		m_ModelMaxZ = meshMax.z * SCALE;
		m_ModelMinX = meshMin.x * SCALE;
		m_ModelMaxX = meshMax.x * SCALE;
		m_ModelMeasured = true;
	}
}

void AuExpManager::SetCarBounds(const AuCarExpVector& min, const AuCarExpVector& max)
{
	//Automation works in CENTIMETRES and AC works in metres. The preview camera never
	//noticed because it only ever compares this box against itself, so the units cancel;
	//the model does not, and a first attempt wrote a car 341 metres long. AC loaded it
	//and then crashed in the renderer.
	//
	//Rather than hard-coding the conversion, the scale is detected: nothing on four
	//wheels is twenty metres long, so a box that big is being quoted in centimetres.
	float scale = 1.0f;

	if ((max.z - min.z) > 20.0f || (max.x - min.x) > 20.0f)
	{
		scale = 0.01f;
	}

	m_CarBounds.minX = min.x * scale;
	m_CarBounds.minY = min.y * scale;
	m_CarBounds.minZ = min.z * scale;

	m_CarBounds.maxX = max.x * scale;
	m_CarBounds.maxY = max.y * scale;
	m_CarBounds.maxZ = max.z * scale;

	//Anything still outside what a road vehicle can be is thrown away, so the writer
	//falls back to its generic box rather than producing something AC chokes on
	const float length = m_CarBounds.maxZ - m_CarBounds.minZ;
	const float width = m_CarBounds.maxX - m_CarBounds.minX;

	if (length < 1.0f || length > 20.0f || width < 0.5f || width > 5.0f)
	{
		m_CarBounds = AuExpKn5::Bounds();
	}
}


//The stand-in model. The wheel dummies are placed from the bounding box rather than from
//the suspension data, because that never reaches the DLL - close enough for a box, and
//the real geometry will supersede all of this anyway.
void AuExpManager::SavePlaceholderModel()
{
	//THE WHEELBASE IS CORRECTED HERE, BEFORE ANYTHING READS IT.
	//
	//Automation's reported figure and its own tyre matrices disagree on some cars: a
	//lifted truck reported 3.2 while the matrices sat at +1.61526 and -1.75572, a real
	//3.371. The matrices are where Automation actually drew the wheels; the reported
	//number has been through its own bookkeeping.
	//
	//This used to be patched into the PHYSICS token alone, which fixed suspensions.ini
	//and left every other reader on the old value - and the graphics hubs are one of
	//those readers. So the car got its wheel dummies at +/-1.600 while the body had been
	//shifted to put the axles at +/-1.6855, and both wheels sat 85 mm inboard of their
	//own arches while the file said the right thing. Two numbers for one quantity.
	//
	//Correcting the source instead means the hubs, the colliders, the flame anchors, the
	//fixture reference frame and the token all read the same wheelbase. It has to happen
	//before PlaceFixtures, which is the first thing that uses it.
	if (m_WheelMatrixKnown[0] && m_WheelMatrixKnown[1])
	{
		const float measured = m_TyreMatrix[0][2] - m_TyreMatrix[1][2];

		//THE CEILING SCALES WITH THE CAR, because a flat 6 m was a road car's assumption.
		//
		//A shared land-speed car - an 8.8 m body with its wheels almost at the tips - measured
		//around 8 m between the axles, was thrown out as nonsense, and fell back to
		//Automation's reported 3 m. Both axles then sat at +/- 1.5 m, bunched in the middle of
		//a car three times that long, which is exactly how it looked.
		//
		m_WheelbaseMeasured = measured;

		//THERE IS NO UPPER BOUND, DELIBERATELY, AND THERE USED TO BE.
		//
		//It was 6 m, and it threw away a real car: a land-speed build measured 6.47 m between
		//its axles, was rejected, and fell back to Automation's reported 3 m - which put both
		//axles at +/- 1.5 m, bunched in the middle of an 8.8 m car. Raising the limit was the
		//wrong instinct twice over; the question worth asking was whether the limit bought
		//anything at all.
		//
		//It did not. An upper bound can only guard against a wildly large reading, which
		//nobody has ever seen, and the price of being wrong about where to put it is
		//substituting a WORSE number - Automation's reported figure is the very thing this
		//measurement exists to overrule.
		//
		//The lower bound stays, because it guards something real: a front/rear mix-up comes
		//back NEGATIVE and zero is a wheelbase of nothing, and both would reach the axle
		//placement and the rake angle. 0.5 m is the same threshold every other consumer of
		//this value already applies before trusting it.
		if (measured > 0.5f)
		{
			m_Geometry.wheelbase = measured;
			m_WheelbaseTaken = true;
		}
	}

	//AND THE WHEEL RADII, for the same reason and from the same kind of evidence - see
	//the note in CaptureWheels. The ground datum, the hub heights and tyres.ini all read
	//these, so like the wheelbase they are corrected once, here, before any consumer.
	for (int axle = 0; axle < 2; axle++)
	{
		const float measured = m_TyreMeshRadius[axle];

		//The band only rejects nonsense. A kart is around 0.13 and a truck 0.50.
		if (measured > 0.10f && measured < 0.90f)
		{
			if (axle == 0) m_Geometry.wheelRadiusFront = measured;
			else           m_Geometry.wheelRadiusRear = measured;
		}
	}

	//Fixtures are still in their own local spaces until this runs, so it has to come
	//before anything reads the model or measures where they ended up.
	PlaceFixtures();

	//AFTER placing, because it compares an exhaust tip's position against its fixture's and
	//neither is in car space until PlaceFixtures has run.
	MirrorMissingExhaustTip();

	//Paint it in the car's own colour, sampled out of the preview render
	unsigned char r = 128, g = 128, b = 128;

	if (m_PreviewImage)
	{
		AuExpImage::SampleBodyColour(m_PreviewImage, r, g, b);
	}

	//The driver's eye, in metres and on the ground datum, for the STEER_HR node. Filled in
	//after the ground is known, further down - recorded here so the intent is in one place.

	//Work out where the ground is in Automation's model space before anything is written.
	//
	//The tyre was the obvious candidate and it does not work: Automation hands over one
	//tyre TEMPLATE centred on its own hub and lets the consumer place it, so it measured
	//y -0.3075 to +0.3075 against a 0.615 diameter - perfectly straddling zero, telling us
	//nothing about the car. The check below still runs, because a future Automation build
	//might place it, and a placed tyre would be the better measurement.
	if (m_TyreMeasured && m_TyreDiameter > 0.1f)
	{
		const float radius = m_TyreDiameter * 0.5f;
		const float measuredHeight = m_TyreMaxY - m_TyreMinY;

		const bool looksLikeATyre = measuredHeight > m_TyreDiameter * 0.8f
			&& measuredHeight < m_TyreDiameter * 1.2f;

		const bool placedOnTheCar = m_TyreMinY > -radius * 0.5f;

		if (looksLikeATyre && placedOnTheCar)
		{
			m_Geometry.groundY = m_TyreMinY;
			m_Geometry.groundKnown = true;
		}
	}

	//The brake hub, which beats both of the anchors below.
	//
	//The hub is concentric with the axle by construction, so its centre sits exactly one
	//wheel radius above the road - no assumption about which space anything is in, and no
	//inference from a bounding box. Its X and Z came out at 0.6499 and -1.1998 against an
	//expected 0.665 and -1.2, which is the check that the placed space is what we think it
	//is, so the Y from the same measurement can be trusted.
	//
	//On the first car this put the road at -0.138 where the preview box said -0.104. The
	//difference is 3.4 cm of ride height, and it is why the car sat visibly lower in AC than
	//in Automation. A ruler in Automation put the sill at 110-130 mm; the hub datum gives
	//134 mm and the preview box 100 mm, so the hub is the one that agrees.
	if (m_BrakeHubKnown[0] && m_Geometry.wheelRadiusFront > 0.05f)
	{
		const float hubRaw = m_BrakeHubY[0] - m_BodyOffsetY * 0.01f;
		const float candidate = hubRaw - m_Geometry.wheelRadiusFront;

		//A body sits above the road, and never by more than a wheel radius. Outside that
		//something upstream is wrong and the older anchors are the safer answer.
		if (candidate < 0.0f && candidate > -m_Geometry.wheelRadiusFront)
		{
			m_Geometry.groundY = candidate;
			m_Geometry.groundKnown = true;
			m_GroundFromHub = true;
		}
	}

	//THE SAME MEASUREMENT, FROM THE TYRE'S MATRIX, which every car has.
	//
	//The tyre matrix's translation is the axle centre and the tyre mesh arrives spanning
	//exactly plus and minus its radius about that centre, so a radius below it is the road.
	//It depends on nothing that can be switched off: custom suspension sends no brake meshes,
	//which is what made the hub fallbacks necessary in the first place, and a car can arrive
	//with no body mesh at all - but the tyres are always there.
	//
	//Agrees with the hub matrix where both exist: on the car this was found on, hub gives
	//0.380812 - 0.3675 = 0.0133 and tyre gives 0.380834 - 0.3675 = 0.0133.
	if (!m_Geometry.groundKnown && m_WheelMatrixKnown[0]
		&& m_Geometry.wheelRadiusFront > 0.05f)
	{
		const float axle = m_TyreMatrix[0][1] - m_BodyOffsetY * 0.01f;
		const float candidate = axle - m_Geometry.wheelRadiusFront;

		//WITHIN a wheel radius of the origin, on EITHER side. Where the body's origin sits
		//relative to the road is the designer's business - see the note below.
		//THE AXLE has to be near the origin, NOT the road.
		//
		//This tested the ROAD - axle minus a wheel radius - against plus or minus a wheel
		//radius, which quietly demands the axle sit AT OR ABOVE the model origin. That holds
		//on a normal car and fails on anything lifted: a truck whose origin sits 118 mm above
		//its axle puts the road 478 mm down, outside a 360 mm window, so both routes were
		//thrown away and the body was left where Automation had it - which is the whole
		//"NOT FOUND" failure, showing up as a ride height that is simply not applied.
		//
		//The axle centre is the thing that sits near the origin height, so that is what gets
		//checked. Same width, and it still rejects a matrix that means something else.
		//AND THE WINDOW IS THE CAR'S HEIGHT, NOT A WHEEL RADIUS.
		//
		//How far Automation's model sits from its own origin is a property of the BODY. Scaling
		//the tolerance to the WHEEL punishes small wheels for no reason: a pedal car put its
		//axle 0.38 m above the origin on a 0.18 m radius, missed the window by 20 mm, and lost
		//its ride height entirely - the body was left where Automation had it.
		//
		//The car's height is the right scale, and it still rejects a matrix that means
		//something else, because those are wrong by a factor rather than by a margin.
		float datumWindow = m_Geometry.wheelRadiusFront;

		if (m_Geometry.carHeight > datumWindow)
		{
			datumWindow = m_Geometry.carHeight;
		}

		if (axle > -datumWindow && axle < datumWindow)
		{
			m_Geometry.groundY = candidate;
			m_Geometry.groundKnown = true;
			m_GroundFromTyreMatrix = true;
		}
	}

	//THE SAME MEASUREMENT, FROM THE HUB'S MATRIX, when no brake meshes arrived to average.
	//
	//A car with CUSTOM SUSPENSION gets no brake and no suspension meshes at all - Automation
	//sends them empty - so the block above never runs and the preview box takes over. On the
	//Group C car that put the body 5.3 cm too low.
	//
	//The hub's TRANSFORM is still handed over even when its mesh is not, and it says the same
	//thing: the translation is the axle's position, so a wheel radius below it is the road.
	//Checked against the two cars where the vertex measurement DOES work, this agrees with it
	//to about two millimetres:
	//
	//    Bweb   vertices -0.136579   matrix -0.138376   1.8 mm apart
	//    GT3    vertices -0.144233   matrix -0.146669   2.4 mm apart
	//
	//which is close enough to trust where there is nothing else. Same guard as above, and
	//the body offset comes off it the same way - the matrix is in centimetres.
	if (!m_Geometry.groundKnown && m_CornerMatrixKnown[0][0]
		&& m_Geometry.wheelRadiusFront > 0.05f)
	{
		const float hubRaw = m_CornerMatrix[0][0][13] * 0.01f - m_BodyOffsetY * 0.01f;
		const float candidate = hubRaw - m_Geometry.wheelRadiusFront;

		//NOT "must be below the origin". That assumption threw away a good measurement on a
		//car whose origin sits 13 mm below the road - the candidate came out POSITIVE, was
		//rejected, and the chain fell through to the preview camera box, which failed too.
		//Where the origin sits relative to the road is the car designer's business; the datum
		//only has to be within a wheel radius of it.
		//THE AXLE has to be near the origin, NOT the road.
		//
		//This tested the ROAD - axle minus a wheel radius - against plus or minus a wheel
		//radius, which quietly demands the axle sit AT OR ABOVE the model origin. That holds
		//on a normal car and fails on anything lifted: a truck whose origin sits 118 mm above
		//its axle puts the road 478 mm down, outside a 360 mm window, so both routes were
		//thrown away and the body was left where Automation had it - which is the whole
		//"NOT FOUND" failure, showing up as a ride height that is simply not applied.
		//
		//The axle centre is the thing that sits near the origin height, so that is what gets
		//checked. Same width, and it still rejects a matrix that means something else.
		//Same window as the tyre route above, and for the same reason.
		float hubWindow = m_Geometry.wheelRadiusFront;

		if (m_Geometry.carHeight > hubWindow)
		{
			hubWindow = m_Geometry.carHeight;
		}

		if (hubRaw > -hubWindow && hubRaw < hubWindow)
		{
			m_Geometry.groundY = candidate;
			m_Geometry.groundKnown = true;
			m_GroundFromHubMatrix = true;
		}
	}

	//WHERE THE WHEELS SIT, from the tyre matrices.
	//
	//GATED ON THE TYRE MATRICES, NOT THE BRAKE HUBS. This block used to derive the wheel
	//planes from the hubs and was guarded on having them; it now derives everything from the
	//tyre matrices and that guard was left behind. The one car that reaches here without
	//brake meshes - custom suspension sends none - therefore got neither the corrected track
	//NOR the wheelbase centring, while the two cars with brakes got both. Nothing below
	//reads a hub any more.
	//
	//The old reasoning, kept because it is what the measurements disproved:
	//
	//The two brake hubs measured 0.6524 front and 0.6515 rear - the same lateral position to
	//within a millimetre, which is what a car's hubs should be. Automation's track figures
	//said 1.3300 and 1.2700, putting the two axles 3 cm apart. Both cannot be right, and the
	//hub is a measurement of this car's geometry where the track is a number that has been
	//through Automation's own bookkeeping.
	//
	//Symptom: the rear wheels sat 1.7 cm too far inboard, opening a gap between the tyre and
	//the arch that is obvious next to the same car in Automation.
	//
	//The FRONT is left exactly where it was, because it looks right, and the rear is moved by
	//the difference the hubs report. That way the fix cannot disturb an axle that was fine,
	//and it needs no theory about where along the axle a hub casting's centre falls - only
	//that the same casting sits the same way at both ends.
	//
	//How far a measured wheel plane may sit from Automation's own figure for it and still be
	//believed - see the note beside PLANE_EXPECT_* below for the 19 axles behind these.
	const float PLANE_EXPECT_LOW = -0.06f;
	const float PLANE_EXPECT_HIGH = 0.22f;

	if (m_WheelMatrixKnown[0] || m_WheelMatrixKnown[1])
	{
		//THE HUB'S X SAYS NOTHING ABOUT THE REAR TRACK, and this used to believe it did.
		//
		//The rear plane was "front half-track plus however much further out the rear hub
		//sits than the front one". But both hubs are the same casting in the same place
		//ALONG their axle, so that difference is about a millimetre on every car measured -
		//which forces the rear track to equal the front and throws away the figure
		//Automation actually reported:
		//
		//    car    Automation front/rear     what this produced
		//    Bweb   1.33 / 1.27               1.33 / 1.328
		//    GT3    1.38 / 1.42               1.38 / 1.378
		//
		//Note the front matches Automation EXACTLY on both, because the front plane was
		//taken from the track in the first place. Only the rear was invented, and it was
		//wrong in opposite directions on the two cars - too wide by 5.8 cm on one, too
		//narrow by 4.2 cm on the other, which is why the GT3's wheels sat visibly sunk into
		//its arches. The +/-10 cm guard was far too generous to catch it.
		//
		//THE TYRE'S MATRIX IS THE WHEEL PLANE, and it beats both the hub and the reported
		//track.
		//
		//The tyre MESH is a template - it arrives centred on its own hub, spanning exactly
		//plus and minus its radius, which is why it was written off as carrying no placement.
		//Its MATRIX is another matter, and nothing here was reading it. Measured on three
		//cars, against the half-track that was being used instead:
		//
		//    car    axle   tyre matrix x   half-track used   short by
		//    Bweb    F        0.6867           0.665           22 mm
		//    Bweb    R        0.6651           0.635           30 mm
		//    GT3     F        0.7677           0.690           78 mm
		//    GT3     R        0.7823           0.710           72 mm
		//    GRPC    F        0.8682           0.820           48 mm
		//    GRPC    R        0.8434           0.780           63 mm
		//
		//EVERY axle on EVERY car is wider than the reported track, which is exactly the
		//complaint - the wheels sat sunk into the arches on all three. Automation's "track"
		//figure is evidently not measured between tyre centres, whereas this is: it is where
		//Automation puts the tyre.
		//
		//Corroborated by the one number already known good: the Bweb's rear comes out at
		//1.330 here, against the 1.328 the old hub arithmetic produced and which looked
		//right on that car. The hub method only ever agreed by accident, and only there.
		//
		//The rim's matrix is NOT usable for this - it reads the same on both axles of all
		//three cars (0.685, 0.73, 0.815), so it carries no per-axle placement at all.
		for (int axle = 0; axle < 2; axle++)
		{
			if (!m_WheelMatrixKnown[axle])
			{
				continue;
			}

			const float plane = m_TyreMatrix[axle][0];
			const float reported =
				(axle == 0 ? m_Geometry.trackFront : m_Geometry.trackRear) * 0.5f;

			//BELIEVABLE ON ITS OWN TERMS, then checked against the BRAKE HUB rather than
			//against Automation's reported track.
			//
			//The old test demanded the measured plane sit within a third of the reported
			//track, which is circular: the reported track is the number this whole block
			//exists to distrust. It held on ordinary cars and broke on an extreme one. A
			//lifted truck on huge offset wheels measured 1.106 front and 1.170 rear against
			//a reported 0.805 and 0.745, so BOTH axles were rejected and the car was given
			//physics wheels 30 cm per side inboard of the ones it draws.
			//
			//The hub is the arbiter instead, because it is measured the same way the tyre
			//matrix is and is independent of it. Across 22 axles the tyre plane sits between
			//-24 mm and +90 mm of its own hub - a real physical span, the hub face sitting
			//inboard of the wheel centreline. That truck's tyre matrix gives +80 and +166,
			//in family with everything else; its reported track gives -221 and -259, which
			//would put the wheel centre INBOARD of the hub it bolts to.
			//A CENTRELINE WHEEL IS NOT NONSENSE - IT IS A THREE-WHEELER.
			//
			//This guard rejected anything under 0.3 as a misreading, which is right for the
			//truck whose reported track was absurd and wrong for a car with one central
			//wheel. The Vierwiel's rear tyre matrix says x = 0.036 - Automation stating
			//plainly that the axle has a single wheel on the centreline - and it was being
			//thrown away and replaced with 0.68, putting the pair 1.36 m apart.
			//
			//Both installed three-wheelers use a track of that order and simply let the two
			//wheels overlap: ft_morgan_3_wheeler 0.088 at the rear, legion_reliant_supervan_3
			//0.068 at the FRONT. GRAPHICS_OFFSETS is all zeros on both, so there is no
			//ghosting or hidden mesh involved.
			//
			//0.15 separates the two cases with room to spare: a single wheel measures 0.03 to
			//0.05 here, and the narrowest real half-track in the whole installed fleet is
			//0.48. Nothing lands between.
			if (plane < 0.15f)
			{
				m_SingleWheelAxle[axle] = true;

				if (axle == 0)
				{
					m_Geometry.wheelPlaneFront = plane;
				}
				else
				{
					m_Geometry.wheelPlaneRear = plane;
				}

				continue;
			}

			if (plane < 0.3f || plane > 1.5f)
			{
				continue;
			}

			//AUTOMATION STATES WHERE THE WHEEL SITS, AND THE HUB IS NOT ALWAYS A WITNESS.
			//
			//A bus came through 30 cm per side narrow at the rear: its tyre matrix measured
			//1.0395 and was thrown away, so it was built on the reported 0.7431 - a 1.49 m
			//track under a body 2.50 m wide, with the wheels tucked inside the arches and
			//the thing unstable enough at speed to be reported as a wobble.
			//
			//What rejected it was the hub test below. That test assumes the hub face sits
			//just inboard of the wheel centreline, which held across 22 axles of ordinary
			//cars. A bus axle is not that: its hub casting reads 0.424, so the wheel sits
			//0.62 m outboard of it and the measurement looked like nonsense.
			//
			//So there is a second witness now, and it is not a mesh at all. Automation's
			//editor moves a wheel out with Front_Wheel_Offset / Rear_Wheel_Offset, and the
			//body carries BaseFrontTrackWidth / BaseRearTrackWidth - both plain numbers in
			//the api, neither touched by whatever the exporter can or cannot capture. The
			//script adds them and sends the sum (see PLANE_EXPECT_*).
			//
			//MEASURED ACROSS 19 AXLES of the cars exported so far: the tyre matrix sits
			//between 3.6 and 11.5 cm OUTBOARD of that sum, median 6.8 cm - a real, tight
			//bias, presumably the tyre's own dish, and it does not grow with the offset. A
			//regression puts one offset unit at 1.034 mm, which is what confirms the unit:
			//the bus's two axles carry offsets of 49.5 and 235.5 and land 7.2 and 6.1 cm
			//out, so a wrong scale would have separated them by 19 cm.
			//
			//The window is therefore -6 to +22 cm, which is that band with about 10 cm of
			//margin either side. Inside it the measurement is vouched for and the hub is
			//not consulted; outside it, or with no figure to check against, nothing changes.
			const float expect = (axle == 0 ? m_Geometry.planeExpectFront
			                                : m_Geometry.planeExpectRear);

			m_WheelPlaneExpect[axle] = expect;
			m_WheelPlaneVouched[axle] = expect > 0.1f
				&& plane - expect >= PLANE_EXPECT_LOW
				&& plane - expect <= PLANE_EXPECT_HIGH;

			//THE HUB'S MATRIX, NOT ITS MESH. m_BrakeHubX is a centroid of captured hub
			//VERTICES, and a car that sends no hub or disc mesh leaves it at zero - which is
			//exactly what the truck above did, so the check below was skipped on the one car
			//that needed it. Automation still hands over the hub's MATRIX in that case, and
			//its translation is the same quantity: on a car where both exist they agree to
			//7.6 mm (0.6905 against 0.69814). SDK translations are centimetres.
			float hub = m_BrakeHubX[axle];

			if (m_CornerMatrixKnown[axle][0])
			{
				hub = m_CornerMatrix[axle][0][12] * 0.01f;
			}

			if (m_WheelPlaneVouched[axle])
			{
				//Automation's own two fields agree with the measurement; nothing the hub
				//says can overturn that.
			}
			else if (hub > 0.1f)
			{
				//Generous either way - this is here to reject nonsense, not to enforce a
				//style. A wheel further out than this is not a wheel placement any more.
				if (plane - hub < -0.12f || plane - hub > 0.30f)
				{
					continue;
				}
			}
			else if (reported > 0.1f
				&& (plane < reported * 0.7f || plane > reported * 1.33f))
			{
				//No hub captured on this axle, so the old test is all that is left
				continue;
			}

			if (axle == 0)
			{
				m_Geometry.wheelPlaneFront = plane;
			}
			else
			{
				m_Geometry.wheelPlaneRear = plane;
			}
		}

		//AND WHERE THE AXLES SIT ALONG THE CAR, from the same matrices.
		//
		//AC puts the model origin at the middle of the wheelbase. Most cars arrive that way
		//already - the Bweb and the GT3 centre to within 0.6 mm - but a Group C car came
		//through with its axles at +1.42852 and -1.2215. Those sum to its 2.65 wheelbase
		//exactly, so the wheelbase itself is right; the body is simply 10.35 cm forward of
		//where it belongs, and the wheels sat wrong in their arches because of it.
		//
		//MOVING THE WHEELS WOULD ACHIEVE NOTHING. AC drives the WHEEL_ nodes from the
		//physics at runtime, so whatever they are written with is overwritten; the body is
		//the only thing that can move. Every consumer of body space adds bodyShiftZ.
		if (m_WheelMatrixKnown[0] && m_WheelMatrixKnown[1])
		{
			const float midpoint = (m_TyreMatrix[0][2] + m_TyreMatrix[1][2]) * 0.5f;

			//A car this far off is not off-centre, it is misread
			if (midpoint > -0.5f && midpoint < 0.5f)
			{
				m_Geometry.bodyShiftZ = -midpoint;
			}
		}
	}

	//Failing that, use the PREVIEW CAMERA'S bounding box, which turns out to be in
	//ground-datum space while the body mesh is not.
	//
	//The proof is that the two cannot both be in the same space. On the Bweb the box ran
	//y 0.1004 to 1.3412 while the body ran -0.0036 to 1.1272 - the box bottoms out a
	//tenth of a metre ABOVE the body it is supposed to contain, which is only possible if
	//they are measured from different origins. Reading the box as ground-datum makes
	//everything line up: the body's floor sits 0.1004 above the road, its roof lands at
	//1.2312, and the remaining 0.11 up to the box top is the rear wing standing proud of
	//the roof. A 100 mm ride height is also what the car looks like in Automation.
	//
	//So the offset between the two spaces is boxMin - bodyMin, and the body's floor ends
	//up exactly at the box's own minimum.
	if (!m_Geometry.groundKnown && m_ModelMeasured && m_CarBounds.IsValid()
		&& m_CarBounds.minY > 0.02f && m_CarBounds.minY < 0.35f)
	{
		m_Geometry.groundY = m_ModelMinY - m_CarBounds.minY;
		m_Geometry.groundKnown = true;
	}

	//There is no third anchor, and CAR_HEIGHT is not one - it is kept only as a check.
	//
	//Anchoring on the roof looked promising: if Automation's Height were measured road to
	//roof, the body's highest vertex would be that same point. It is not. On the Bweb the
	//quoted height came back 1.13082 against a body spanning -0.00363 to 1.12719, which is
	//1.13082 exactly - so Height is the BODY MESH'S OWN height, and using it as a road-to-
	//roof figure just says the body is already on the ground. It is worth exporting anyway,
	//because bodyMax - bodyMin ought to equal it and a mismatch would mean something has
	//gone wrong upstream.
	//
	//Nor is RIDE_HEIGHT one. Automation's SuspensionDetails.RideHeight reads 0.2005 here
	//against a body that really sits at 0.1004 - a ruler in Automation put it at 110-130 mm
	//to the sideskirt - so lifting by it stands the car visibly too tall.

	//The driver's eye onto the ground datum, in metres, so the writer can place STEER_HR.
	//Automation hands this over as data - it is the one piece of cockpit placement that does
	//not have to be inferred from geometry, and geometry could not do it anyway.
	if (m_HaveCameras)
	{
		const float SCALE = 0.01f;
		const float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

		m_Geometry.driverEyeX = m_DriverCam.x * SCALE;
		m_Geometry.driverEyeY = m_DriverCam.y * SCALE + lift;
		m_Geometry.driverEyeZ = m_DriverCam.z * SCALE + m_Geometry.bodyShiftZ;
		m_Geometry.driverEyeKnown = true;
	}

	//Real geometry when Automation gave us any, the box otherwise. The box is not dead
	//code - it is the fallback if a body ever fails to arrive, and AC will not run a car
	//with no model at all.
	//Before the model is written, because it adds a mesh and a material to it
	//Only now, because it needs the ground datum as well as the track and the axles - and
	//the datum is not settled until the block above has run. Called any earlier it silently
	//used a ground of zero and put the suspension a whole wheel radius too low.
	//The car's ATTITUDE, before anything measures the body. See RakeBody.
	RakeBody();

	RebaseCorners();

	//AND THEN WHAT OF IT CAN SWING - after the rebase, because it measures against the hub
	SplitSuspensionForTravel();

	BuildFloorPan();

	//After the floor pan, which finds the shell by looking for parts whose names begin
	//BODY, and before the model, lights.ini and the LOD config, all of which name meshes
	//Before the merge on purpose: each panel is squared up against its own geometry rather
	//than pooled with every other panel that shares its material.
	SquareUpPerforationUVs();

	//Before the merge, while a part is still ONE fixture. After it, a part is every copy of
	//a material scattered over the whole car, which is the wrong unit for this entirely.
	SimplifyParts();

	MergeParts();

	//After the merge, which is what keeps the glass a mesh of its own, and before the model,
	//because choosing the glass also re-lays its uvs - see LayMirrorUVs
	ChooseMirrors();

	//The same pass: what each painted material is made of, before the textures are built
	ApplyPaintFlakes();

	//THE CAMERAS ARE FIXTURE-LIST POINTS, AND NEED THE SAME DATUM CORRECTION AS ONE.
	//
	//Automation's driver and bonnet cameras are not free data: every car carrying the "Driver Cam
	//Export Positioner" and "Bonnet Cam Export Positioner" fixtures hands over exactly those
	//fixtures' coordinates, to the hundredth of a centimetre, on all nine checked. So they sit in
	//the fixture list's frame, and that frame reaches the vertices' through the rule
	//FixturePivotToBody already applies to gauge pivots: list + the alignment's datum gap - the
	//body mesh's own offset.
	//
	//On a car with a body shell those last two cancel - the Jemini GTC measures 27.4 cm against a
	//27.8 cm body, the R271 29.8 against 30.7 - which is why the eye was right everywhere it had
	//been checked. The IMSA Tijdbom Vierwiel has NO body mesh, so nothing cancels its 21.0 cm
	//gap, and both cameras came out 21 cm low: the eye down in the seat, where its seat mesh sits
	//at 0.24 m and the uncorrected eye only 0.47 m above that.
	//
	//Same threshold as the writer's, so a camera and a pivot on the same car always take the same
	//reading of which frame they are in.
	m_CameraDatumFix = 0.0f;

	if (m_HaveCameras && m_AlignmentByPosition)
	{
		const float fix = (m_AlignmentResidual - m_BodyOffsetY) * 0.01f;

		if (fabsf(fix) >= 0.05f)
		{
			m_CameraDatumFix = fix;
			m_Geometry.driverEyeY += fix;
		}

		//AND THE TILT, on a car whose list comes over raked against its meshes. Not gated on the
		//threshold above: a body offset can cancel a shift, never a turn.
		float dy = 0.0f, dz = 0.0f;
		AlignmentPitchShift(m_DriverCam, dy, dz);
		m_Geometry.driverEyeY += dy;
		m_Geometry.driverEyeZ += dz;
	}

	//Told to the writer rather than re-derived there: an empty wheel list means two
	//different things depending on whether the wheels were asked for at all.
	m_Model.wheelsRequested = m_ExportWheels;

	const std::wstring modelPath = m_ExportDirectory + L"\\model.kn5";

	if (!AuExpKn5::WriteCarModel(modelPath.c_str(), m_Model, m_Geometry, m_CarBounds))
	{
		AuExpKn5::WritePlaceholderCar(modelPath.c_str(), m_CarBounds, m_Geometry, r, g, b);
	}

	AuExpKn5::WriteCollider((m_ExportDirectory + L"\\collider.kn5").c_str(), m_CarBounds,
		m_Geometry, m_Model, m_ColliderTriangles);

	//VERTEX AO, from the model exactly as written - CSP matches each record to a mesh by its
	//name and first vertex. Beside model.kn5, where CSP reads a model's patch from (as it does
	//for tracks), so it travels with the car. With the box off, a patch left by an earlier
	//export is removed: one baked for the same geometry would still match and still apply.
	{
		const std::wstring patchPath = m_ExportDirectory + L"\\model.vao-patch";

		if (m_BakeVertexAO)
		{
			m_VaoRan = true;
			if (!AuExpVao::BakeKn5(modelPath, patchPath, m_Vao))
			{
				DeleteFileW(patchPath.c_str());
			}
		}
		else
		{
			DeleteFileW(patchPath.c_str());
		}
	}

	//What the body mesh actually measured, next to what the physics expects. AC ignores
	//stray files at the car root, and having the two sets of numbers side by side is what
	//turns "the body sits too low" into a number rather than another guess.
	//THE BODY BOUNDS ARE A MEANS, NOT A GATE.
	//
	//Everything below is gated on having measured the body, and that measurement is taken in
	//exactly one place: when a mesh arrives under a BODY prefix. One car through here got none
	//- 159 meshes in its model and not a single BODY_* among them - so the flag stayed false
	//and twelve outputs vanished together: lights.ini, colliders.ini, mirrors.ini, flames.ini,
	//the CSP config, the driver pose, the shadow textures, the paint shop, the sound bank AND
	//the geometry report. The car came out with no working lights and nothing to explain why.
	//
	//The bounds describe the assembled model, so when no body mesh arrives they are taken from
	//the parts the model is built from instead. Everything downstream then behaves normally and
	//the report says where the numbers came from.
	if (!m_ModelMeasured && !m_Model.parts.empty())
	{
		bool any = false;

		for (size_t p = 0; p < m_Model.parts.size(); p++)
		{
			const std::vector<AuExpKn5::Vertex>& verts = m_Model.parts[p].vertices;

			for (size_t v = 0; v < verts.size(); v++)
			{
				if (!any)
				{
					m_ModelMinX = m_ModelMaxX = verts[v].px;
					m_ModelMinY = m_ModelMaxY = verts[v].py;
					m_ModelMinZ = m_ModelMaxZ = verts[v].pz;

					any = true;
					continue;
				}

				if (verts[v].px < m_ModelMinX) m_ModelMinX = verts[v].px;
				if (verts[v].px > m_ModelMaxX) m_ModelMaxX = verts[v].px;
				if (verts[v].py < m_ModelMinY) m_ModelMinY = verts[v].py;
				if (verts[v].py > m_ModelMaxY) m_ModelMaxY = verts[v].py;
				if (verts[v].pz < m_ModelMinZ) m_ModelMinZ = verts[v].pz;
				if (verts[v].pz > m_ModelMaxZ) m_ModelMaxZ = verts[v].pz;
			}
		}

		if (any)
		{
			m_ModelMeasured = true;
			m_ModelMeasuredFromParts = true;
		}
	}

	if (m_ModelMeasured)
	{
		//These run BEFORE the report so the report can describe what they did. Written
		//after it, their counts were always zero and the report claimed nothing had
		//happened while lights.ini and the driver pose were both being written correctly.
		WriteCollidersIni();
		WriteLightsIni();

		//BEFORE WriteExtConfig, which needs the panel's name and canvas size to declare the
		//scriptable display that paints it
		WriteDigitalInstruments();
		WriteExtConfig();
		if (m_ExportDriver)
		{
			CopyDriverPose();
		}

		//The sound bank belongs HERE, with the rest of what the report describes, and not at
		//the end where the empty sfx folder is made. Put there it ran AFTER the report, which
		//then said "NO DONOR BANK FOUND" while a perfectly good bank was being written a
		//moment later - the same trap the note above is about, and the second time it has
		//caught this file.
		CreateDirectory((m_ExportDirectory + L"\\sfx").c_str(), nullptr);
		//A BORROWED BANK BY DEFAULT, and a silent one on request.
		//
		//The silent bank is the only version a car can be given away with, so it was briefly
		//the default. That was the wrong call: almost everyone exports cars to drive
		//themselves, where borrowing a bank from their own Assetto Corsa is both legal and
		//the only way to have tyres, wind, gear shifts and backfires at all. Defaulting to
		//silent trades a working car for a licensing problem the average user will never
		//have.
		//
		//Type "silent" in the sound donor box for the version that can be shared - which is
		//also what to do once CSP is supplying those sounds and the trade disappears.
		if (_wcsicmp(m_SoundDonorAsked.c_str(), L"silent") == 0
			|| _wcsicmp(m_SoundDonorAsked.c_str(), L"none") == 0)
		{
			WriteSilentSound();
		}
		else
		{
			CopyDonorSound();
		}
		WriteFlamesIni();
		WriteMirrorsIni();
		WriteShadowTextures();

		//AFTER the textures: it declares the quad they were drawn into.
		WriteAmbientShadowsIni();
		WriteLodConfig();
		WritePaintShop();

		//BUILT IN MEMORY, written once at the end as UTF-8 - see the note beside the write.
		std::wostringstream report;

		//WHICH BUILD MADE THIS, first - a report is only useful against the code that wrote it.
		report << L"Automation -> Assetto Corsa exporter " << ACEXPORTER_VERSION_STRING << L"\n\n";

		{
			//FIRST, BECAUSE IT IS A FAILURE. An image that did not save used to announce itself
			//with a modal dialog mid-export; it is listed here instead. See AuExpImage::Failures.
			const std::vector<std::wstring>& imageFailures = AuExpImage::Failures();

			if (!imageFailures.empty())
			{
				report << L"IMAGES THAT DID NOT SAVE (" << imageFailures.size()
					<< L"). The car may be missing its preview, livery swatch, badge or "
					L"ground shadows:\n";

				for (size_t i = 0; i < imageFailures.size(); i++)
				{
					report << L"  " << imageFailures[i] << L"\n";
				}

				report << L"\n";
			}

			if (m_ModelMeasuredFromParts)
			{
				report << L"NO BODY MESH ARRIVED. Automation called AddBodyMesh with nothing "
					L"usable, so the bounds below were measured from the assembled parts "
					L"instead. Everything that depends on them - lights, colliders, mirrors, "
					L"flames, the CSP config, the driver pose, the shadows, the paint shop - "
					L"used to be skipped silently when this happened, along with this "
					L"report.\n\n";
			}

			report << L"Body mesh as Automation handed it over, in metres:\n";
			report << L"  Y " << m_ModelMinY << L" to " << m_ModelMaxY << L"\n";
			report << L"  Z " << m_ModelMinZ << L" to " << m_ModelMaxZ << L"\n\n";
			//Cutouts live or die on these. Automation alpha-tests holes away against an
			//opacity map rather than cutting the geometry, so a material with no map can
			//have no hole - and if nothing here has one, the holes arrive some other way.
			{
				unsigned int tested = 0, mapped = 0, stamped = 0;

				for (size_t i = 0; i < m_Model.materials.size(); i++)
				{
					if (m_Model.materials[i].alphaTest) tested++;
					if (m_Model.materials[i].opacityTexture) mapped++;
					if (m_Model.materials[i].stamped) stamped++;
				}

				report << L"Cutouts:\n";
				report << L"  " << tested << L" of " << (unsigned int)m_Model.materials.size()
					<< L" materials alpha-tested, " << mapped << L" with an opacity map, "
					<< stamped << L" stamped\n";

				if (m_Model.stampTexture)
				{
					report << L"  stamp map " << m_Model.stampTexture->GetWidth() << L"x"
						<< m_Model.stampTexture->GetHeight()
						<< L"  format " << (int)m_Model.stampTexture->GetFormat() << L"\n";
				}
				else
				{
					report << L"  NO STAMP MAP ARRIVED - grills and vents cannot open up\n";
				}

				//Every material, so a wrong colour or a hole in the wrong place can be
				//traced to the material it came from rather than guessed at
				report << L"\n  material                          tint      flags\n";

				for (size_t i = 0; i < m_Model.materials.size(); i++)
				{
					const AuExpKn5::Material& mat = m_Model.materials[i];

					report << FormatW(L"    %-32hs  %02X%02X%02X   ",
						mat.name.c_str(), mat.r, mat.g, mat.b);

					if (mat.isBodyPaint)   report << L"bodypaint ";
					else if (mat.isPaint)  report << L"paint ";

					if (mat.transparent)   report << L"glass ";
					if (mat.alphaTest)     report << L"alphatest ";

					if (mat.stamped)
					{
						report << L"stamp:" << mat.stampChannel;

						if (mat.stampPriority) report << L"! ";
						else report << L" ";
					}

					if (mat.useStamp)      report << L"USES-STAMP ";

					if (mat.opacityTexture)
					{
						report << L"opacity:" << mat.opacityTexture->GetWidth() << L"x"
							<< mat.opacityTexture->GetHeight()
							<< L"/fmt" << (int)mat.opacityTexture->GetFormat()
							<< L"/ch" << (int)mat.opacityChannel << L" ";
					}

					report << L"cutoff:" << mat.alphaRef;

					//Where the cutout actually came from, and how much of the map it cuts.
					//"none" means nothing in the whole pipeline had a hole for this material.
					if (mat.twoSided) report << L" twosided";

					//Only where it might matter - a paint material whose tint looks wrong, or
					//one blending its map toward a tint, where knowing the other two says
					//whether the flat colour really is the one Automation meant to show
					//THE TOP BYTE OF THE TINT, on glass only.
					//
					//Only bits 0-23 are read as the colour and bits 24-31 are thrown away.
					//The SDK's default tint is 0xFFFFFFFF, which is what an ARGB word with a
					//full alpha looks like - so if Automation carries a glass material's
					//transparency anywhere, that byte is where it would be. Glass opacity is
					//a flat constant here at the moment, so this is worth knowing.
					//Automation's own figure and what actually went into the model, so a
					//window that looks wrong can be traced without another export
					if (mat.transparent)
					{
						wchar_t glassLine[64];
						swprintf_s(glassLine, L" opacity:%u/255(wrote %u)",
							(unsigned int)((mat.rawTint >> 24) & 0xFF),
							(unsigned int)mat.glassAlpha);
						report << glassLine;
					}

					//THE SECOND TINT IS PRINTED FOR EVERYTHING, not just for paint.
					//
					//A cast iron fixture came out near-black in AC and red in Automation.
					//All eleven texture slots on it are empty - the whole look is procedural,
					//built in Automation's shader from a main colour, a speckle colour and a
					//DIRT colour composited over the top - and the tint the SDK hands us is
					//the base without the dirt. The car file has the dirt at 880808 and our
					//tint at 252020, which is the main and speckle blend and nothing else.
					//
					//The one channel that could still be carrying it is the second tint, and
					//it was only ever printed for paint materials - so on every non-paint
					//material a second tint that exists is indistinguishable from one that
					//does not. Same failure as the texture slots nobody probed.
					{
						wchar_t tints[96];
						swprintf_s(tints, L" 2nd:%06X emis:%06X cc:%.3f",
							mat.secondaryTint & 0xFFFFFF, mat.emissiveTint & 0xFFFFFF,
							mat.clearCoat);
						report << tints;
					}

					if (mat.diffuseLerp > 0.001f)
					{
						wchar_t lerpText[32];
						swprintf_s(lerpText, L" lerp:%.2f", mat.diffuseLerp);
						report << lerpText;
					}

					//How stretched this material's mapping is, on both uv sets. A square
					//texture only stays square where this is near 1.
					{
						float a0 = 0, a1 = 0, per = 0;

						MeasureUVStretch((int)i, a0, a1, per);

						if (a0 > 0.0f)
						{
							report << L"  uv0stretch:" << a0;

							if (a1 > 0.0f)
							{
								report << L"/uv1:" << a1;
							}

							report << L"@" << per << L"perM";
						}
					}

					report << L"  shade:" << mat.shadeClass << L"  diffuse:" << mat.diffuseNote
						<< (mat.glossNote[0] != 0 ? L"  gloss:" : L"") << mat.glossNote
						<< L"  other:" << mat.otherMaps
						<< L"  mask:" << mat.maskSource;

					if (mat.maskTotalPixels > 0)
					{
						report << L"/" << mat.maskCutPixels << L"of" << mat.maskTotalPixels;
					}

					//All four stamp layers measured in THIS material's own patch, so the
					//layer-to-channel mapping can be read off the numbers rather than
					//assumed. The SDK only says a layer lives in "one of R, G, B or A".
					if (mat.stamped)
					{
						report << L"  layers[A,R,G,B]:" << mat.stampProbe[0] << L","
							<< mat.stampProbe[1] << L"," << mat.stampProbe[2] << L","
							<< mat.stampProbe[3];
					}

					report << L"\n";
				}

				report << L"\n";
			}

			report << L"Meshes captured:\n";
			report << L"  " << (unsigned int)m_Model.parts.size() << L" chunks, "
				<< (unsigned int)m_Model.materials.size() << L" materials, "
				<< m_FixtureCount << L" fixture meshes\n";

			//WHAT THE ENGINE IS, reported whether or not a bank was picked. This used to sit
			//inside the donor block, so an export that kept an existing bank said nothing
			//about the engine at all - and the cylinder hunt is the one thing worth reading.
			report << L"  engine: ";

			if (m_EngineCylinders > 0)
			{
				report << m_EngineCylinders << L" cylinders (from "
					<< m_CylindersFrom.c_str() << L")";
			}
			else
			{
				report << L"cylinder count NOT FOUND ("
					<< (m_CylindersFrom.empty() ? L"nothing reported" : m_CylindersFrom.c_str())
					<< L")";
			}

			report << L", " << (m_EngineTurbo ? L"forced induction" : L"naturally aspirated")
				<< L", " << m_EngineLitres << L" litres, revs to " << m_EngineRpmLimit
				<< L"\n";
			//EVERY LAMP, AND WHAT AUTOMATION CALLS IT.
			//
			//Written because three attempts at "why does a headlight fire on the brake pedal" all
			//failed the same way: guessing from what came OUT of the classifier instead of looking
			//at what went IN. Colour said the untinted meshes were housings - but a white bulb
			//behind red glass is a real brake light. Position said a brake light cannot be at the
			//front - but joke cars put them there, and an ABS telltale lives in the cabin.
			//
			//BeamNG gets this right by never collapsing the types: it emits a channel per function
			//straight from the material - lowbeam, brake, signal_L, reverse, ignitionLevel. AC has
			//two channels, so SOME mapping is unavoidable here; what is avoidable is choosing it
			//without ever having seen what Automation actually reports.
			report << L"\n  lamps, as their MATERIAL types them - which is known to be unreliable:\n";

			for (size_t lp = 0; lp < m_Model.parts.size(); lp++)
			{
				const int lmi = m_Model.parts[lp].material;

				if (lmi < 0 || lmi >= (int)m_Model.materials.size())
				{
					continue;
				}

				const int lt = m_Model.materials[lmi].lightType;

				if (lt < 0)
				{
					continue;
				}

				//BOTH INDICATOR TYPES PRINT AS "Indicator". Naming a side here would be a
				//claim this line cannot support: the side comes from the mesh's x in each
				//writer, not from the type, and printing IndicatorRight for all ten of them
				//is what made a working left/right split look like a bug.
				static const wchar_t* kLampNames[] = { L"HeadLight", L"TailLight", L"BrakeLight",
					L"Indicator", L"Indicator", L"Reverse", L"Running" };

				report << L"    " << m_Model.parts[lp].name.c_str() << L"  ->  "
					<< ((lt >= 0 && lt < 7) ? kLampNames[lt] : L"None")
					<< L"   material " << m_Model.materials[lmi].name.c_str()
					<< L"   tint " << (int)m_Model.materials[lmi].r << L","
					<< (int)m_Model.materials[lmi].g << L","
					<< (int)m_Model.materials[lmi].b
				<< L"   emits " << std::hex << m_Model.materials[lmi].lightColour
				<< std::dec << L"\n";
			}



			if (m_ExhaustPipesMirrored > 0)
			{
				report << L"\n  exhaust: the outlet is a mirrored pair, so "
					<< m_ExhaustPipesMirrored
					<< L" unpaired pipe mesh(es) near it were completed\n";
			}

			if (m_ExhaustTipsBare > 0 || m_ExhaustTipsMirrored > 0)
			{
				report << L"\n  exhaust tips: "
					<< m_ExhaustTipsBare
					<< L" fixture(s) had no pipe, "
					<< m_ExhaustTipsMirrored
					<< L" mesh(es) mirrored across to cover them\n";
			}

			//THE FLOOR PAN AGAINST THE LOWEST FIXTURE. A large gap means something hangs
			//below the floor, and whether that SHOULD hold the car up depends on what it is:
			//a splitter should, a mudflap should not. Printed so a real car can settle it.
			if (m_FloorShellKnown)
			{
				report << L"\n  collider floor, in AC's space: body shell "
					<< m_FloorShell
					<< L", lowest of everything "
					<< m_FloorParts
					<< L" (gap "
					<< (m_FloorShell - m_FloorParts)
					<< L" m - anything much above zero is a fixture hanging low)\n";
			}
			else
			{
				report << L"\n  collider floor: NO BODY MESH, so the floor is the lowest of"
					<< L" everything, at " << m_FloorParts << L"\n";
			}

			//A THREE-WHEELER, if either axle turned out to be on the centreline.
			for (int sw = 0; sw < 2; sw++)
			{
				if (!m_SingleWheelAxle[sw])
				{
					continue;
				}

				report << L"\n  THREE-WHEELER: the "
					<< (sw == 0 ? L"FRONT" : L"REAR")
					<< L" axle has ONE central wheel. Track "
					<< ((sw == 0 ? m_Geometry.wheelPlaneFront : m_Geometry.wheelPlaneRear) * 2.0f)
					<< L" m - the two wheels sit coincident, as both installed"
					<< L" three-wheelers do. Tyre width is left as Automation gave it.\n";
			}

			if (!m_DriverHiddenBy.empty())
			{
				report << L"\n  driver hidden by "
					<< m_DriverHiddenBy.c_str() << L"\n";
			}

			//So the conversion is visible without opening the data folder. The motor's own
			//figures are written into engine.ini's header by the Lua, which is the side that
			//knows them.
			report << L"\n  fixture parts before merging: " << m_FixturePartsSeen
				<< L", name indices " << m_FixtureIndexLow << L".." << m_FixtureIndexHigh
				<< L", " << m_FixtureIndexDistinct << L" distinct"
				<< L"\n";

			{
				report << L"\n  fixture mesh indices as received:\n";

				int column = 0;

				for (std::map<int, std::string>::const_iterator it = m_FixtureKinds.begin();
					it != m_FixtureKinds.end(); ++it)
				{
					report << L"    " << it->first << L"=" << it->second.c_str();

					if (++column % 6 == 0)
					{
						report << L"\n";
					}
				}

				report << L"\n";
			}

			//BOTH LISTS IN FULL, ONCE, so the correspondence can be worked out OFFLINE instead of
			//guessed at one export at a time. Five rules have now been tried and each was inferred
			//from a single number in this report; with the fixture list and the mesh placements
			//side by side the mapping is arithmetic rather than a hypothesis.
			{
				report << L"\n  fixture list as received (index, kind, mirrored, x y z cm):\n";

				for (size_t f = 0; f < m_FixtureTypeList.size(); f++)
				{
					report << L"    " << (int)(f + 1) << L" "
						<< m_FixtureTypeList[f].c_str() << L"\n";
				}

				report << L"\n  mesh placements as captured (index, x y z cm, reach cm):\n";

				for (std::map<int, MeshPlace>::const_iterator it = m_MeshPlaces.begin();
					it != m_MeshPlaces.end(); ++it)
				{
					wchar_t line[160];
					swprintf_s(line, L"    %d %.2f %.2f %.2f %.2f ", it->first,
						it->second.x, it->second.y, it->second.z, it->second.reach);
					report << line
						<< (m_FixtureKinds.count(it->first)
							? m_FixtureKinds[it->first].c_str() : "(no surviving mesh)")
						<< L"\n";
				}
			}

			report << L"\n  prop alignment: script listed "
				<< (int)m_FixtureTypeList.size() << L" fixture types, the model carried "
				<< (int)m_FixtureKinds.size() << L" mesh indices, "
				<< (int)m_FixtureAlignment.size() << L" positions resolved"
				<< L" (" << m_AlignmentSecondPass << L" of them by the looser same-type second pass)";

			if (m_AlignmentByPosition)
			{
				wchar_t how[256];
				swprintf_s(how,
					L" - matched on WHERE THEY SIT, keeping both lists in order (vertical datum differs by %.1f cm"
					L", list tilted %.2f deg against the meshes, %.1f cm fore and aft)\n",
					m_AlignmentResidual, m_AlignmentPitch * 180.0f / 3.14159265f, m_AlignmentAlong);
				report << how;
			}
			else
			{
				report << (m_AlignmentExact
					? L" - could not match on position; the mirror flag accounts for every mesh so it is trusted"
					: L" - could not match on position; the type sequence alone is walked")
					<< L" (" << m_AlignmentMirrored << L" mirrored, "
					<< m_AlignmentPlaces << L" mesh placements kept, list positions "
					<< (m_AlignmentListHasPositions ? L"present" : L"MISSING")
					<< L")\n";
			}

			for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
			{
				if (m_PropMesh[p] < 0)
				{
					continue;
				}

				report << L"\n  PROP " << AuExpKn5::PropSlots[p].object
					<< L": marker position " << m_PropMesh[p]
					<< L" -> mesh "
					<< (m_FixtureAlignment.count(m_PropMesh[p])
						? m_FixtureAlignment[m_PropMesh[p]] : -1)
					<< L" -> "
					<< (m_PropFound[p].empty()
						? std::string("NO MESH WITH THAT INDEX - not named")
						: m_PropFound[p] + ", kept out of the merge").c_str()
					<< L"\n";

				//WHICH ARROW THE MARKER NAMED, said in the colours Automation's own fixture
				//editor draws. A whole round of testing went on a car exported from a
				//description that had not been saved: the axis in the line below was the one
				//the OLD marker asked for, and nothing on the page said which marker that was.
				{
					static const wchar_t* kArrow[] = { L"RED (x)", L"GREEN (y)", L"BLUE (z)" };
					const int named = m_Geometry.propAxis[p];

					report << L"    marker asked for the "
						<< ((named >= 1 && named <= 3) ? kArrow[named - 1] : L"default GREEN (y)")
						<< L" arrow";

					if (m_Geometry.propHandbrakeTurn[p] != 0.0f)
					{
						report << L", " << m_Geometry.propHandbrakeTurn[p] << L" deg of travel";
					}

					if (m_Geometry.propHandbrakeSlide[p] != 0.0f)
					{
						const float slide = m_Geometry.propHandbrakeSlide[p];

						report << L" and " << (slide < 0.0f ? -slide : slide)
							<< (slide < 0.0f ? L" m of slide inwards (not used)" : L" m of slide outwards (not used)")
							<< L", from the marker's own move fields";
					}

					report << L"\n";
				}

				{
					wchar_t note[256];
					swprintf_s(note,
						L"    fixture rotation %.1f / %.1f / %.1f deg, turns about %+.3f,%+.3f,%+.3f%s\n",
						m_Geometry.propRot[p][0], m_Geometry.propRot[p][1], m_Geometry.propRot[p][2],
						m_Geometry.propAxisUsed[p][0], m_Geometry.propAxisUsed[p][1],
						m_Geometry.propAxisUsed[p][2],
						m_Geometry.propAxisTilted[p] == 3 ? L" - MEASURED as the panel's long edge, where a hinge is"
						: (m_Geometry.propAxisTilted[p] == 2 ? L" - tilted by the fixture rotation, settled on the needle's own flat"
						: (m_Geometry.propAxisTilted[p] == 1 ? L" - tilted by the fixture rotation" : L"")));
					report << note;
				}

				//THE SHAPE THE HINGE WAS TAKEN FROM, so the measurement can be argued with
				//instead of trusted: a door is a flat rectangle hung on its long edge, and all
				//three extents are what say whether this part is one.
				if (m_Geometry.propPanel[p][0] > 0.0f)
				{
					report << L"    panel measures " << m_Geometry.propPanel[p][0]
						<< L" m along that edge, " << m_Geometry.propPanel[p][1]
						<< L" across it and " << m_Geometry.propPanel[p][2] << L" thick\n";

					//And what the script does with it - see WriteHandbrakeScript
					report << L"    turns about a line " << (m_Geometry.propPanel[p][1] * 0.5f)
						<< L" m inside the car from its middle, so it ends square to the body at "
						L"the edge of its frame (the marker's slide is reported, not used)\n";
				}

				//AND WHAT IT TURNS ABOUT. A pivot that is not ON the part is the fault that put
				//a bus's needles 28 cm off their own dials, so the distance is printed every
				//time rather than only when something else goes wrong.
				if (m_Geometry.propPivotFromMesh[p] >= 0)
				{
					wchar_t note[256];
					swprintf_s(note,
						L"    pivot from the %s, %.1f cm from the middle of the part%s\n",
						m_Geometry.propPivotFromMesh[p] == 1 ? L"mesh placement" : L"fixture list",
						m_Geometry.propPivotMiss[p] * 100.0f,
						m_Geometry.propPivotMiss[p] > 0.10f
							? L" - THAT IS TOO FAR, it will swing rather than turn" : L"");
					report << note;
				}

				if (m_AlignmentPicks.count(m_PropMesh[p]))
				{
					const AlignPick& pick = m_AlignmentPicks[m_PropMesh[p]];
					wchar_t note[256];
					swprintf_s(note,
						L"    three nearest placements: mesh %d at %.1f cm, mesh %d at %.1f cm,"
						L" mesh %d at %.1f cm%s\n",
						pick.nearMesh[0], pick.nearDistance[0],
						pick.nearMesh[1], pick.nearDistance[1],
						pick.nearMesh[2], pick.nearDistance[2],
						(pick.runnerUp > 0.0f && pick.runnerUp < pick.distance * 1.5f)
							? L" - TOO CLOSE TO CALL" : L"");
					report << note;
				}
			}

			if (m_SteerMeshIndex >= 0)
			{
				report << L"\n  STEERING WHEEL: the car names fixture instance "
					<< m_SteerMeshIndex
					<< L" -> mesh "
					<< (m_FixtureAlignment.count(m_SteerMeshIndex)
						? m_FixtureAlignment[m_SteerMeshIndex] : -1)
					<< L" -> "
					<< (m_SteerMeshFound.empty()
						? std::string("NO MESH WITH THAT INDEX - not renamed")
						: m_SteerMeshFound + ", kept out of the merge and renamed STEER_HR").c_str()
					<< L"\n";

				if (m_AlignmentPicks.count(m_SteerMeshIndex))
				{
					const AlignPick& pick = m_AlignmentPicks[m_SteerMeshIndex];
					wchar_t note[256];
					swprintf_s(note,
						L"    three nearest placements: mesh %d at %.1f cm, mesh %d at %.1f cm,"
						L" mesh %d at %.1f cm%s\n",
						pick.nearMesh[0], pick.nearDistance[0],
						pick.nearMesh[1], pick.nearDistance[1],
						pick.nearMesh[2], pick.nearDistance[2],
						(pick.runnerUp > 0.0f && pick.runnerUp < pick.distance * 1.5f)
							? L" - TOO CLOSE TO CALL" : L"");
					report << note;
				}

				//THE FIXTURE'S OWN THREE AXES AS THIS EXPORT DERIVED THEM, because the rake of a
				//steering column is the one thing left that cannot be read back out of the finished
				//model: the node's frame is BUILT from this, so a wrong basis and a correct one that
				//happened to be upright look identical afterwards. Printed so the next export
				//answers it instead of another guess.
				for (size_t s = 0; s < m_Model.parts.size(); s++)
				{
					if (m_Model.parts[s].name != "STEER_HR")
					{
						continue;
					}

				if (m_Geometry.steerPivotFromMesh >= 0)
				{
					wchar_t note[256];
					swprintf_s(note,
						L"    pivot from the %s, %.1f cm from the middle of the wheel%s\n",
						m_Geometry.steerPivotFromMesh == 1 ? L"mesh placement" : L"fixture list",
						m_Geometry.steerPivotMiss * 100.0f,
						m_Geometry.steerPivotMiss > 0.15f
							? L" - THAT IS TOO FAR, it will swing rather than turn" : L"");
					report << note;
				}

					report << L"    fixture axes as derived:";

					for (int a = 0; a < 3; a++)
					{
						wchar_t line[128];
						swprintf_s(line, L"  %c %+.3f %+.3f %+.3f", L"XYZ"[a],
							m_Model.parts[s].axis[a][0],
							m_Model.parts[s].axis[a][1],
							m_Model.parts[s].axis[a][2]);
						report << line;
					}

					report << L"\n";
					break;
				}
			}

			if (m_IsElectric)
			{
				report << L"\n  ELECTRIC: `!ev!` in the Automation description."
					<< L" No flames written - see engine.ini for the motor.\n";
			}

			//The collision shell, against the fleet it has to sit among.
			report << L"\n  collider.kn5: "
				<< m_ColliderTriangles
				<< L" triangles (871 stock and mod colliders: median 96, p90 176; a"
				<< L" plain box is 12 and only 3 of them ship one)\n";

			//Automation gives no underside, so this is generated unless asked not to
			if (m_SoundKept)
			{
				report << L"  sound: kept the bank already in sfx - delete that folder to "
					L"have a donor picked again (engine revs to " << m_EngineRpmLimit
					<< L")\n";
			}
			else if (!m_SoundDonor.empty())
			{
				if (!m_DonorRefused.empty())
				{
					report << L"  sound: " << m_DonorRefused.c_str()
						<< L" - fell back to the automatic pick\n";
				}

				if (m_SoundReplacedOld)
				{
					report << L"  sound: REPLACED the bank already in sfx - an exporter before 0.2.2 "
						L"gave it new GUIDs, and on public CSP and plain AC such a bank plays no engine\n";
				}

				if (!m_DonorReason.empty())
				{
					report << L"  sound donor chosen on: " << m_DonorReason.c_str() << L"\n";
				}

				report << L"  sound: bank borrowed from " << m_SoundDonor.c_str()
					<< L" (" << m_EngineLitres << L" litres, engine revs to "
					<< m_EngineRpmLimit << L", that bank covers " << m_DonorRpm
					<< L"), " << m_SoundEvents << L" events re-pointed in sfx/GUIDs.txt"
					<< (m_SoundMapOwn ? L" (from the donor's own sfx/GUIDs.txt - a mod car)" : L"")
					<< L"\n";

				//NO EVENTS MEANS NO ENGINE. The bank is there and loads, but nothing in the map
				//points at it - how players without the right Kunos DLC got a silent engine
				//until 2026-12-01.
				if (m_SoundEvents == 0)
				{
					report << L"    WARNING: no engine events were found for that bank, so the "
						L"engine will be silent - name a donor in the exporter settings\n";
				}

				if (m_SoundRpmShort)
				{
					report << L"    WARNING: no installed car revs as high as this engine, "
						L"so the sound will cut out near the limiter\n";
				}
			}
			else
			{
				report << L"  sound: NO DONOR BANK FOUND - the car will be silent and "
					L"Content Manager will call it broken\n";
			}

			if (!m_PaintFlakes.empty())
			{
				report << L"  metallic flake: " << (unsigned int)m_PaintFlakes.size()
					<< L" of Automation's paints carry some, matched onto "
					<< m_PaintFlakesApplied
					<< L" materials by tint. The pattern is shared in car_paint.dds, tiled 35 "
					L"times across a panel; each colour's own amount rides in its diffuse alpha\n";
			}

			if (!m_PaintShine.empty())
			{
				report << L"  paint gloss: ";

				for (std::map<unsigned int, float>::const_iterator it = m_PaintShine.begin();
					it != m_PaintShine.end(); ++it)
				{
					wchar_t line[96];
					const std::map<unsigned int, float>::const_iterator r =
						m_PaintRough.find(it->first);

					if (r == m_PaintRough.end())
					{
						swprintf_s(line, L"%s#%06X shininess %.3f", it == m_PaintShine.begin()
							? L"" : L", ", it->first, it->second);
					}
					else
					{
						swprintf_s(line, L"%s#%06X shininess %.3f roughness %.3f",
							it == m_PaintShine.begin() ? L"" : L", ", it->first, it->second,
							r->second);
					}

					report << line;
				}

				report << L". The highlight's tightness follows these, relative to the car's own "
					L"median - Automation's scale is not known here, and these are the numbers "
					L"to read it off\n";
			}

			if (!m_TellTales.empty())
			{
				report << L"  dash warning lamps: "
					<< (unsigned int)(m_TellTales.size() - m_TellTalesUnknown)
					<< L" of " << (unsigned int)m_TellTales.size()
					<< L" wired to the car's own state by extension/telltales.lua\n";

				for (size_t t = 0; t < m_TellTales.size(); t++)
				{
					report << L"    " << m_TellTales[t].c_str() << L"\n";
				}
			}

			if (m_HandbrakeParts > 0)
			{
				report << L"  parking brake: " << m_HandbrakeParts
					<< L" part(s) given a node of their own and turned from the lever by "
					L"extension/handbrake.lua - on a bus these are its doors\n";
			}

			if (m_CameraCount > 0)
			{
				report << L"  cameras.ini: " << m_CameraCount
					<< L" F6 views placed from this car's own body. AC's CHASE cameras are "
					L"global - 3.0 m and 3.9 m behind the origin, set in system/cfg - so on a "
					L"long car they sit inside the bodywork and the view named CHASE here is "
					L"the way round that\n";
			}

			if (!m_MirrorCandidates.empty())
			{
				report << L"  mirrors.ini: " << m_MirrorCount << L" written from "
					<< (unsigned int)m_MirrorCandidates.size()
					<< (m_MirrorFixtures.empty()
						? L" meshes in the MIRROR fixture, chosen by shape"
						: L" meshes in the fixtures the car painted AC_MIRROR")
					<< L" (glass is the one facing the driver, most negative)\n";

				for (size_t i = 0; i < m_MirrorCandidates.size(); i++)
				{
					report << L"    " << m_MirrorCandidates[i].c_str() << L"\n";
				}
			}

			if (!m_ScreenMesh.empty() && m_ScreenW > 0)
			{
				report << L"  dash screen: " << m_ScreenMesh.c_str()
					<< L" painted by CSP at " << m_ScreenW << L"x" << m_ScreenH
					<< L" (extension/dash.lua)\n";
			}

			if (!m_InfoPositions.empty())
			{
				report << L"  infotainment (AC_INFO): " << m_InfoReport.c_str() << L"\n";
			}

			if (m_DashLeds > 0 || m_DashScreen)
			{
				report << L"  digital_instruments.ini: " << m_DashLeds
					<< L" shift lights up to " << m_EngineRpmLimit << L" rpm"
					<< (m_DashScreen ? L", plus the dash screen" : L", no screen found")
					<< L"\n";
			}

			if (!m_DrivetrainEfficiency.empty())
			{
				report << L"  drivetrain efficiency: " << m_DrivetrainEfficiency.c_str()
					<< L" - power.lut carries torque AT THE WHEELS, ui_car.json the crank figure\n";
			}

			if (m_FlameCount > 0)
			{
				report << L"  flame textures: "
					<< (m_FlameTextureSource.empty()
						? std::wstring(L"NONE FOUND - the game will crash, install any car with flames")
						: (L"copied from " + m_FlameTextureSource))
					<< L" (" << (m_FlameTextureBytes / 1024) << L" KB), "
					<< L"flame_presets.ini written so they are read as version 2\n";

				report << L"  flames.ini: " << m_FlameCount << L" written from the "
					<< (m_FlamesFromPath
						? L"exhaust PATH - this car has no EFT_EXHAUST fixture"
						: L"exhaust fixtures") << L"\n";

				if (m_ExhaustPathsDropped > 0)
				{
					report << L"    " << m_ExhaustPathsDropped
						<< (m_ExhaustDroppedByFlag
							? L" path(s) dropped: Automation says they join another line rather"
							  L" than reach a tip\n"
							: L" path(s) dropped: another pipe carried on past them, so they"
							  L" ended at a junction rather than at an opening\n");
				}

				report << m_FlameNote;
			}

			report << L"  Automation high resolution export: "
				<< (m_HighResolution ? L"yes" : L"no") << L"\n";

			report << L"  engine samples offered by Automation: " << m_SamplesOffered
				<< L" (" << m_SampleLayout.c_str() << L")";

			if (m_SamplesWritten > 0)
			{
				report << L", " << m_SamplesWritten << L" written to sfx-samples at "
					<< m_SampleRate << L" Hz, " << m_SampleSeconds << L" seconds total";
			}

			report << L"\n";
			if (m_GrainMeshesFixed > 0)
			{
				report << L"  tiling grains re-projected: " << m_GrainMeshesFixed
					<< L" mesh(es) whose uvs were unusable in BOTH sets. Keeping Automation's"
					L" own density - only the aspect and the rotation were wrong. Materials"
					L" with no diffuse map and artwork carrying an opacity map are left"
					L" alone\n" << m_GrainNote;
			}

			if (m_PerforationMeshesFixed > 0)
			{
				report << L"  perforation masks re-projected: " << m_PerforationMeshesFixed
					<< L" mesh(es) onto their own plane, KEEPING Automation's own hole size "
					L"(the geometric mean of its two uv densities) and correcting only the "
					L"stretch and rotation. Worst was stretched " << m_PerforationWorstStretch
					<< L" to 1 before - Automation's uvs for these are both stretched AND "
					L"rotated, and neither uv set is usable\n";
			}

			if (!m_StampOffBodyNote.empty())
			{
				report << L"  free-placed fixtures (field 22) resolved to " << m_FreeFixtureMeshes << L" mesh(es); " << m_StampErased << L" more surface(s) the stamp would have cut 90% away also kept free of it\n";
				report << L"  body stamp kept off 3D and interior fixtures:\n" << m_StampOffBodyNote;
			}

			report << L"  meshes merged by material: " << m_MergedBefore << L" -> "
				<< m_MergedAfter
				<< L" (lamps and glass keep their own, so lights.ini can still name them)\n";
			if (m_PaintShopEntries > 0)
			{
				report << L"  cm_paintshop.json: " << m_PaintShopEntries
					<< L" entries, one per shared texture ("
					<< (m_MetalInPaintShop ? L"paint and metal" : L"paint only")
					<< L")\n";
			}

			report << L"  cm_lods_generation.json: car paint as texture:car_paint.dds "
				L"plus " << m_LodConfigPaint
				<< L" mesh names, either of which CM can match on; " << m_LodConfigStickers
				<< L" sticker meshes named, back faces dropped at LOD C and D\n";
			report << L"  coincident triangles dropped: " << m_CoincidentDropped
				<< L" (two faces in the same place, shaded alike - Automation doubles its rims)\n";
			report << L"  floor pan: ";

			if (!m_ExportFloorPan)
			{
				report << L"off\n\n";
			}
			else if (m_FloorPanQuads == 0)
			{
				//NOT BUILDING ONE IS THE RIGHT ANSWER ON A 3D-FIXTURE CAR, and saying so
				//matters: the old wording called this a failure and sent someone looking for
				//a bug. A car with no body shell has to have its underside modelled by the
				//author, because there is no shell to leave open - so the fixtures already
				//close the shadow, and a generated pan would be a second floor over a real one.
				bool anyBody = false;

				for (size_t p = 0; p < m_Model.parts.size() && !anyBody; p++)
				{
					anyBody = m_Model.parts[p].name.compare(0, 4, "BODY") == 0;
				}

				report << (anyBody
					? L"asked for, but nothing was built - the body was too odd a shape to "
						L"close safely"
					: L"not needed - this car has no body shell, so it is built from 3D "
						L"fixtures that model their own underside and close the shadow "
						L"themselves") << L"\n\n";
			}
			else
			{
				report << m_FloorPanQuads << L" strips at y " << m_FloorPanY << L"\n\n";
			}

			//The optional meshes, and what each checkbox was set to. Without this there is
			//no way to tell an unticked box from a capture that silently found nothing.
			report << L"\nOptional meshes:\n";
			report << L"  detailed wheels " << (m_ExportWheels ? L"ON" : L"off")
				<< L"   engine " << (m_ExportEngine ? L"ON" : L"off")
				<< L"   exhaust " << (m_ExportExhaust ? L"ON" : L"off")
				<< L"   chassis " << (m_ExportChassis ? L"ON" : L"off")
				//The driver is here because a report of "the box does nothing" cannot be told
				//apart from "the box never arrived" without seeing what the plugin was handed
				<< L"   driver " << (m_ExportDriver ? L"ON" : L"off") << L"\n";

			if (!m_VaoRan)
			{
				report << L"  vertex AO off - no model.vao-patch written\n";
			}
			else if (m_Vao.ok)
			{
				wchar_t line[256];
				swprintf_s(line, L"  vertex AO: model.vao-patch, %d meshes, %d vertices, mean %.0f of 255 open, "
					L"%d cut-out and %d glass materials left out of the shading, %.1fs\n",
					m_Vao.meshes, m_Vao.vertices, m_Vao.meanOpen, m_Vao.cutMaterials, m_Vao.glassMaterials,
					m_Vao.seconds);
				report << line;
			}
			else
			{
				report << L"  vertex AO FAILED: " << std::wstring(m_Vao.error.begin(), m_Vao.error.end()) << L"\n";
			}

			const wchar_t* cornerNames[4] = { L"LF", L"RF", L"LR", L"RR" };

			for (int c = 0; c < 4; c++)
			{
				size_t wheelVerts = 0;

				for (size_t w = 0; w < m_Model.wheels[c].size(); w++)
				{
					wheelVerts += m_Model.wheels[c][w].vertices.size();
				}

				report << L"  wheel " << cornerNames[c] << L": "
					<< (unsigned int)m_Model.wheels[c].size() << L" chunks, "
					<< (unsigned int)wheelVerts << L" verts"
					<< (m_Model.wheels[c].empty() ? L"  (generated cylinder)" : L"") << L"\n";
			}

			report << L"  rim mirroring, as Automation reported it / as applied:\n";
			report << L"    front  left " << (m_WheelMirrorFlags[0][0] ? L"yes" : L"no ")
				<< L"/" << (m_WheelMirrorUsed[0][0] ? L"yes" : L"no ")
				<< L"   right " << (m_WheelMirrorFlags[0][1] ? L"yes" : L"no ")
				<< L"/" << (m_WheelMirrorUsed[0][1] ? L"yes" : L"no ") << L"\n";
			report << L"    rear   left " << (m_WheelMirrorFlags[1][0] ? L"yes" : L"no ")
				<< L"/" << (m_WheelMirrorUsed[1][0] ? L"yes" : L"no ")
				<< L"   right " << (m_WheelMirrorFlags[1][1] ? L"yes" : L"no ")
				<< L"/" << (m_WheelMirrorUsed[1][1] ? L"yes" : L"no ") << L"\n";

			report << L"  brakes " << (m_ExportBrakes ? L"ON" : L"off")
				<< L"   suspension " << (m_ExportSuspension ? L"ON" : L"off") << L"\n";
			report << L"  brake chunks " << m_BrakeChunks
				<< L" (disc " << m_DiscChunks << L" on ksBrakeDisc)"
				<< L"   suspension chunks " << m_SuspChunks << L"\n";
			if (m_Geometry.wheelPlaneRear > 0.1f)
			{
				report << L"  physics TRACK now follows those planes: front "
					<< (m_Geometry.wheelPlaneFront * 2.0f) << L" rear "
					<< (m_Geometry.wheelPlaneRear * 2.0f)
					<< L"   (Automation reported " << m_Geometry.trackFront << L" and "
					<< m_Geometry.trackRear << L")\n";
			}

			//THROUGH HalfTrack, so this line cannot disagree with where the wheels were
			//actually put - it had its own copy of the 0.1 floor and so reported 0.66 on a
			//car whose wheels are at 0.026.
			report << L"  wheel planes: front " << HalfTrack(0)
				<< L"  rear " << HalfTrack(1)
				<< L"   (from the tyre matrices, not the reported track)\n";
			if (m_Geometry.bodyShiftZ > 0.001f || m_Geometry.bodyShiftZ < -0.001f)
			{
				report << L"  body moved " << m_Geometry.bodyShiftZ
					<< L" m along Z so the axle midpoint sits on the origin, where AC "
					L"expects it - the wheelbase itself was already right\n";
			}

			if (m_ExhaustMeshesOffered > 0)
			{
				report << L"  exhaust tips: " << m_ExhaustTipMeshes << L" kept of "
					<< m_ExhaustMeshesOffered
					<< L" offered, with the exhaust system switched off\n";

				report << L"      nearest mesh came within "
					<< sqrtf(m_ExhaustNearestGap < 0.0f ? 0.0f : m_ExhaustNearestGap)
					<< L" cm of an end of the pipe, and the cut-off is 25\n";

				if (m_ExhaustPathKnown)
				{
					report << L"      the line runs " << m_ExhaustPathHead[0] << L","
						<< m_ExhaustPathHead[1] << L"," << m_ExhaustPathHead[2]
						<< L"  to  " << m_ExhaustPathTail[0] << L","
						<< m_ExhaustPathTail[1] << L"," << m_ExhaustPathTail[2]
						<< L"  (centimetres, Automation's own space)\n";
				}

				//EVERY CANDIDATE, KEPT OR NOT. The tailpipe is the one furthest back and
				//smallest; the run of pipe is long and reaches forward. Boxes are in
				//Automation's own centimetres, the same space as the path above, because
				//that is the space the decision is made in.
				for (size_t c = 0; c < m_ExhaustCandidates.size(); c++)
				{
					const ExhaustCandidate& cand = m_ExhaustCandidates[c];

					report << L"      [" << (unsigned int)c << L"] "
						<< (cand.kept ? L"kept    " : L"dropped ")
						<< cand.verts << L" verts"
						<< L"   x" << cand.minX << L".." << cand.maxX
						<< L"  y" << cand.minY << L".." << cand.maxY
						<< L"  z" << cand.minZ << L".." << cand.maxZ
						<< L"   gap to head " << cand.gapHead
						<< L", to tail " << cand.gapTail << L"\n";
				}
			}

			if (!m_DiscMeshName[0].empty())
			{
				report << L"  brakes.ini [DISCS_GRAPHICS]: " << m_DiscMeshName[0].c_str()
					<< L" and its three siblings, so vanilla AC glows the rotors too\n";
			}

			for (int axle = 0; axle < 2; axle++)
			{
				if (m_WheelMatrixKnown[axle])
				{
					report << L"  " << (axle == 0 ? L"front" : L"rear")
						<< L" wheel matrices: tyre x " << m_TyreMatrix[axle][0]
						<< L" z " << m_TyreMatrix[axle][2]
						<< L"   rim x " << m_RimMatrix[axle][0]
						<< L" z " << m_RimMatrix[axle][2]
						<< L"   SDK tyre width " << m_TyreWidthSdk[axle]
						<< L"   half-track used " << HalfTrack(axle)
						<< L"  (Automation reported "
						<< (axle == 0 ? m_Geometry.trackFront : m_Geometry.trackRear) * 0.5f
						<< L")\n";

					//WHICH WITNESS SPOKE FOR IT. A plane taken on Automation's own offset
					//rather than on the hub is the interesting case, and so is one that
					//neither vouched for - that car is being built on its reported track.
					if (m_WheelPlaneExpect[axle] > 0.1f)
					{
						report << L"    Automation's own figure for that plane: "
							<< m_WheelPlaneExpect[axle]
							<< L" (base track / 2 + wheel offset), measured "
							<< m_TyreMatrix[axle][0] - m_WheelPlaneExpect[axle]
							<< L" m outboard of it - "
							<< (m_WheelPlaneVouched[axle]
								? L"in the fleet's band, so the measurement stands"
								: L"OUTSIDE the band, so the hub had to settle it")
							<< L"\n";
					}
				}

				if (m_RimShiftKnown[axle])
				{
					report << L"  " << (axle == 0 ? L"front" : L"rear")
						<< L" rim centred on its tyre in Y and Z, and moved "
						<< m_RimShiftX[axle]
						<< L" m in X so its outboard edge meets the tyre's, less the sidewall "
						L"bulge - measured off the meshes, not the matrices. Total move "
						<< m_RimShift[axle]
						<< L" m\n";
				}
			}

			report << L"  corner chunks moved: " << m_SuspMoved
				<< L" suspension into the body's space (NOT onto the hub - see the note on "
				L"BODY), " << m_BrakesAnchored << L" brakes anchored on their hub"
				<< L"\n";

			if (m_SuspArmCorners > 0)
			{
				//TRUNCATED, NOT FATAL. swprintf_s does not cut a line that is too long - it calls
				//the invalid-parameter handler and takes Automation down with it. This line was
				//220 characters of buffer for 230 of sentence and crashed the first export that
				//reached it (2026-09-26). _TRUNCATE cuts instead; tools/test_buffers.py checks
				//every fixed buffer against its format.
				wchar_t swinging[512];
				_snwprintf_s(swinging, _TRUNCATE,
					L"  suspension that swings with the wheel: %u corner(s), %u chunk(s), "
					L"turned about each corner's own inboard edge by extension/suspension.lua; "
					L"the shortest arc is %.2f m, and anything reaching across the car - the "
					L"anti-roll bar - stays on the body\n",
					m_SuspArmCorners, m_SuspArmParts, m_SuspArmReachMin);
				report << swinging;

				//And the coilovers taken out of it - FormatW measures before it writes
				if (m_CoilCorners > 0)
				{
					report << FormatW(L"  coilovers that compress: %u corner(s), %u with a spring "
						L"(the rest telescope), %.2f to %.2f m mount to eye - the top stays on the "
						L"body, the bottom rides the arm, the spring is scaled between them\n",
						m_CoilCorners, m_CoilSprings, m_CoilLengthMin, m_CoilLengthMax);
				}
			}
			if (m_BrakesClamped > 0)
			{
				report << L"  brakes clamped inboard of the wheel centre plane on "
					<< m_BrakesClamped << L" corner(s), worst " << m_BrakeClampMax
					<< L" m - a disc or drum lives in the inner half of its wheel, and "
					L"anything past centre shows through the face\n";
			}

			if (m_DiscsRecentred > 0)
			{
				wchar_t discLine[512];
				_snwprintf_s(discLine, _TRUNCATE,
					L"  brake discs: %u put back on the axle they spin about, the worst by "
					L"%.1f mm - Automation delivers them about 1.7%% of their radius off centre - "
					L"and their hubs turn with them on DISC_xx; only the calipers stand still\n",
					m_DiscsRecentred, m_DiscRecentred * 1000.0f);
				report << discLine;
			}

			if (m_CalipersOpened > 0)
			{
				report << FormatW(L"  calipers opened to their discs: %u, split at the gap between "
					L"the pads - the outboard half out by up to %.1f mm, the inboard half in by up to "
					L"%.1f mm - and %u faces that would have run through the spinning disc dropped\n",
					m_CalipersOpened, m_CaliperOpenOutboard * 1000.0f, m_CaliperOpenInboard * 1000.0f,
					m_CaliperFacesDropped);
			}

			report << L"  brakes pulled inboard off the wheel plane by " << m_BrakeInboardShift
				<< L" m\n";
			report << L"  brake assembly anchored by shifting its hub to the wheel centre, by "
				<< m_BrakeAnchorX << L", " << m_BrakeAnchorY << L", " << m_BrakeAnchorZ
				<< L"\n";
			//The brake hub next to the suspension, per axle, in Automation's own units.
			//
			//The brake path places correctly and the suspension does not, so the two matrices
			//side by side are the thing that says why - four attempts at inferring it from
			//where the meshes landed have each been wrong in a different way.
			{
				const wchar_t* axleName[2] = { L"FRONT", L"REAR" };
				const wchar_t* partName[6] = { L"brake hub (places correctly)",
					L"suspension (does not)", L"disc", L"caliper", L"tyre", L"rim" };

				report << L"\n  Corner mesh matrices, raw, as Automation hands them over:\n";

				for (int a = 0; a < 2; a++)
				{
					for (int k = 0; k < 6; k++)
					{
						//A disc or caliper is listed only when it arrived. The hub and the
						//suspension say "not captured" instead, because their ABSENCE is itself
						//a finding - custom suspension sends neither.
						if (!m_CornerMatrixKnown[a][k] && k >= 2)
						{
							continue;
						}

						report << L"    " << axleName[a] << L" " << partName[k] << L"\n";

						if (!m_CornerMatrixKnown[a][k])
						{
							report << L"      not captured\n";
							continue;
						}

						for (int r = 0; r < 4; r++)
						{
							report << L"      ";

							for (int c = 0; c < 4; c++)
							{
								report << m_CornerMatrix[a][k][r * 4 + c] << L" ";
							}

							report << L"\n";
						}

						if (m_CornerVertKnown[a][k])
						{
							report << L"      vertices, as captured  x "
								<< m_CornerVertMin[a][k][0] << L".." << m_CornerVertMax[a][k][0]
								<< L"  y " << m_CornerVertMin[a][k][1] << L".." << m_CornerVertMax[a][k][1]
								<< L"  z " << m_CornerVertMin[a][k][2] << L".." << m_CornerVertMax[a][k][2]
								<< L"\n";
						}

						report << L"      raw box, metres  x "
							<< m_CornerRawMin[a][k][0] << L".." << m_CornerRawMax[a][k][0]
							<< L"  y " << m_CornerRawMin[a][k][1] << L".." << m_CornerRawMax[a][k][1]
							<< L"  z " << m_CornerRawMin[a][k][2] << L".." << m_CornerRawMax[a][k][2]
							<< L"\n";
					}
				}

				report << L"\n";
			}

			report << L"  suspension mirrored, as Automation reported it: front "
				<< (m_SuspMirrorFlag[0] ? L"yes" : L"no ")
				<< L"  rear " << (m_SuspMirrorFlag[1] ? L"yes" : L"no ") << L"\n";

			//Engine, exhaust and chassis go through the fixture path, so they are counted
			//by the node prefix they were given
			const wchar_t* extraLabels[3] = { L"ENGINE", L"EXHAUST", L"CHASSIS" };

			//Taken before the merge - see the note where they are counted
			for (int e = 0; e < 3; e++)
			{
				report << L"  " << extraLabels[e] << L": " << m_ExtraChunks[e]
					<< L" chunks, " << m_ExtraVerts[e] << L" verts\n";
			}

			//What the simplification pass actually removed. A line reading 0% is the sign
			//of a car that was already tessellated sensibly, not of a broken pass.
			if (m_MeshDetail <= 0.0f)
			{
				report << L"  simplify: off\n";
			}
			else
			{
				report << L"  simplify: " << (m_MeshDetail * 1000.0f) << L" mm, "
					<< m_SimplifyBefore << L" -> " << m_SimplifyAfter << L" triangles ("
					<< (m_SimplifyBefore ? (100 - (m_SimplifyAfter * 100 / m_SimplifyBefore))
						: 0) << L"% removed, " << m_SimplifyHeld
					<< L" collapses held back to keep surfaces in place)";

				if (m_SimplifyProtected > 0)
				{
					report << L", " << m_SimplifyProtected
						<< L" left alone on text, plates and interior fixtures"
						<< L" - put a ! after the figure to simplify those too";
				}
				else if (m_SimplifyAll)
				{
					report << L", applied to everything including text and interior";
				}

				report << L"\n";
			}


			//The raw matrices, so a wrong choice above can be worked out arithmetically
			//instead of guessed at. Rows as stored, translation last.
			if (!m_FixtureMatrixSample.empty())
			{
				report << L"Raw placement matrices, one per fixture kind:\n";

				for (std::map<std::string, std::vector<float> >::const_iterator it = m_FixtureMatrixSample.begin();
					it != m_FixtureMatrixSample.end(); ++it)
				{
					report << L"  " << it->first.c_str() << L"\n";

					for (int row = 0; row < 4; row++)
					{
						report << L"    ";

						for (int col = 0; col < 4; col++)
						{
							report << it->second[row * 4 + col] << L" ";
						}

						report << L"\n";
					}
				}

				report << L"\n";
			}

			report << L"Fixture matrices read as: " << m_PlacementChoice.c_str()
				<< L" (chosen by fitting the fixtures to the bodywork)\n\n";

			report << L"Body placement matrix translation, in metres:\n";
			report << L"  " << (m_BodyOffsetX * 0.01f) << L", " << (m_BodyOffsetY * 0.01f)
				<< L", " << (m_BodyOffsetZ * 0.01f)
				<< L"  (fixtures are placed by their own matrix, then rebased by this)\n";

			//THE OTHER NINE NUMBERS, WHICH ARE ASSUMED AND NEVER CHECKED.
			//
			//The body's vertices are kept exactly as delivered while its fixtures are
			//placed and then have the translation above taken off them. Those two agree
			//only if the body's own placement is a pure translation. If there is a scale or
			//a rotation in here, the fixtures are in a frame the bodywork never moved into
			//and they drift further out the further they sit from the origin.
			if (m_BodyMatrixKnown)
			{
				report << L"  the whole matrix, as delivered:\n";

				for (int row = 0; row < 4; row++)
				{
					report << L"    ";

					for (int col = 0; col < 4; col++)
					{
						report << m_BodyMatrix[row * 4 + col] << L" ";
					}

					report << L"\n";
				}

				//ONE THRESHOLD, THE SAME ONE THE CODE ACTS ON.
				//
				//This used to call anything under 0.001 the identity while the un-rotation
				//fired above 0.0001, so a car sitting between the two was told in
				//consecutive lines that its placement was a plain translation and that its
				//fixtures had just been un-rotated. m_BodyRotWorst is the figure the
				//decision was actually made on, so report that one.
				const float worst = m_BodyRotWorst;

				if (!m_BodyRotated)
				{
					report << L"  its 3x3 is the identity to within "
						<< worst << L", so the translation was the whole placement\n";
				}
				else
				{
					//The term is a sine for small angles, and what it costs is that angle
					//times the distance from the origin - which is why the error reverses
					//sign between the nose and the tail.
					const float degrees = asinf(worst < 1.0f ? worst : 1.0f)
						* 57.2957795f;

					const float reach = (m_ModelMaxZ > -m_ModelMinZ)
						? m_ModelMaxZ : -m_ModelMinZ;

					report << L"  its 3x3 is NOT the identity - worst term " << worst
						<< L", about " << degrees << L" degrees\n";

					report << L"  fixtures and suspension brought back through its inverse. "
						L"Left in, that tilt would put them " << (worst * reach * 1000.0f)
						<< L" mm out at each end of the car, above their cuts at one end "
						L"and below them at the other\n";
				}
			}

			if (m_BodyMeshCount > 1)
			{
				report << L"  " << m_BodyMeshCount
					<< L" meshes arrived as BODY. The car's extents come from the FIRST and "
					L"this offset from the LAST, so if they are placed differently the "
					L"bodywork and the fixtures are measured against different origins\n";
			}

			report << L"\n";

			//Same space as the body above, so anything reaching outside the body's own
			//extents is misplaced. The body is the first line of this file.
			if (!m_FixtureBounds.empty())
			{
				//AC SPACE AS WELL AS BODY SPACE.
			//
			//Body space is the exporter's own frame and its origin is wherever Automation
			//left it, so a fixture's numbers there cannot be checked against anything. The
			//BODY node then gets lifted so the tyres sit on the road and shifted so the
			//axle midpoint lands on the origin, and THAT frame has meaning: y is height
			//above the road, z is distance from the middle of the wheelbase. A fixture that
			//looks wrong in game can be measured here.
			//
			//Fixtures are children of BODY, so both moves apply to them exactly as they
			//apply to the bodywork - which is the point. If a fixture and the body disagree
			//in AC space they disagree in body space too, and the fault is upstream of here.
			const float acLift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;
			const float acShiftZ = m_Geometry.bodyShiftZ;

			report << L"Fixtures, in the body's space and then in AC's:\n";
			report << L"  (AC = body + " << acLift << L" in y, + " << acShiftZ
				<< L" in z. For comparison the BODYWORK ends up y "
				<< (m_ModelMinY + acLift) << L".." << (m_ModelMaxY + acLift)
				<< L"  z " << (m_ModelMinZ + acShiftZ) << L".."
				<< (m_ModelMaxZ + acShiftZ) << L")\n";

				for (std::map<std::string, FixtureBounds>::const_iterator it = m_FixtureBounds.begin();
					it != m_FixtureBounds.end(); ++it)
				{
					if (!it->second.any)
					{
						continue;
					}

					report << L"  " << it->first.c_str() << L"  (" << it->second.meshes << L" meshes)\n";

					//The size it ARRIVES at, against the size it ends up. If a fixture turns
					//up already the size it should be on the car, Automation conformed it
					//before export and the matrix must not be re-applied.
					if (it->second.rawAny)
					{
						report << L"      arrives  "
							<< (it->second.rawMaxX - it->second.rawMinX) << L" x "
							<< (it->second.rawMaxY - it->second.rawMinY) << L" x "
							<< (it->second.rawMaxZ - it->second.rawMinZ)
							<< L"   centred "
							<< (it->second.rawMinX + it->second.rawMaxX) * 0.5f << L","
							<< (it->second.rawMinY + it->second.rawMaxY) * 0.5f << L","
							<< (it->second.rawMinZ + it->second.rawMaxZ) * 0.5f << L"\n";
					}

					report << L"      placed   "
						<< (it->second.maxX - it->second.minX) << L" x "
						<< (it->second.maxY - it->second.minY) << L" x "
						<< (it->second.maxZ - it->second.minZ)
						<< L"   x" << it->second.minX << L".." << it->second.maxX
						<< L"  y" << it->second.minY << L".." << it->second.maxY
						<< L"  z" << it->second.minZ << L".." << it->second.maxZ << L"\n";

					//The same box where the car actually is. y is height above the road, so
					//a negative bottom means the fixture hangs below the tyre contact patch.
					report << L"      in AC   "
						<< L"    x" << it->second.minX << L".." << it->second.maxX
						<< L"  y" << (it->second.minY + acLift) << L".."
						<< (it->second.maxY + acLift)
						<< L"  z" << (it->second.minZ + acShiftZ) << L".."
						<< (it->second.maxZ + acShiftZ)
						<< L"   (bottom " << (it->second.minY + acLift)
						<< L" above the road, and the body floor is at "
						<< (m_ModelMinY + acLift) << L")\n";
				}

				//LIPS AND WINGS ONE AT A TIME.
				//
				//The boxes above union every instance of a kind together, so a car with a
				//front lip and a pair of side skirts reports one box four metres long and
				//says nothing about where any of the three actually is. These are the same
				//boxes the aero maths uses, one per fixture, in AC's space - z is distance
				//from the middle of the wheelbase, so the frontmost is the one with the
				//largest z, and y is height above the road.
				if (!m_AeroDevices.empty() || !m_ExhaustTips.empty())
				{
					report << L"  each lip and wing on its own, in AC's space:\n";

					for (size_t d = 0; d < m_AeroDevices.size(); d++)
					{
						const AeroDevice& dev = m_AeroDevices[d];

						report << L"      " << dev.label.c_str()
							<< L"   x" << dev.minX << L".." << dev.maxX
							<< L"  y" << (dev.minY + acLift) << L".." << (dev.maxY + acLift)
							<< L"  z" << (dev.minZ + acShiftZ) << L".."
							<< (dev.maxZ + acShiftZ) << L"\n";
					}

					for (size_t d = 0; d < m_ExhaustTips.size(); d++)
					{
						const AeroDevice& dev = m_ExhaustTips[d];

						report << L"      " << dev.label.c_str()
							<< L"   x" << dev.minX << L".." << dev.maxX
							<< L"  y" << (dev.minY + acLift) << L".." << (dev.maxY + acLift)
							<< L"  z" << (dev.minZ + acShiftZ) << L".."
							<< (dev.maxZ + acShiftZ) << L"\n";
					}
				}

				report << L"\n";
			}


			//Automation's own cameras, in the body's space. The driver camera is the eye
			//position AC needs for the cockpit view and the driver model, and it arrives as
			//data rather than being inferred from a seat mesh - which cannot be identified,
			//because any fixture can serve as a seat.

			report << L"\nLights and driver:\n";
			report << L"  lights.ini: " << m_LightCounts[0] << L" brake meshes, "
				<< m_LightCounts[1] << L" head light meshes\n";
			report << L"  ext_config.ini (CSP): " << m_LightCounts[2]
				<< L" head lamps, " << m_LightCounts[3] << L" indicators, "
				<< m_LightCounts[4] << L" reversing\n";

			//NOT ASKED FOR is its own answer. It used to fall through to "no install found",
			//which 26 reports said on a machine with AC installed and the Driver box unticked.
			if (!m_ExportDriver)
			{
				report << L"  driver: none - the Driver box was off, so the seat is empty\n";
			}
			else if (m_DriverPoseHow == 1)
			{
				report << L"  driver pose kept from the installed " << m_DriverPoseSource
					<< L" - the pose it was last left in\n";
			}
			else if (m_DriverPoseHow == 2)
			{
				report << L"  driver pose borrowed from " << m_DriverPoseSource
					<< L", a base-game car (adjust it with the acTweaker Driver app)\n";
			}
			else if (m_DriverPoseHow == 3)
			{
				report << L"  driver pose borrowed from " << m_DriverPoseSource
					<< L" - no base-game car found (adjust it with the acTweaker Driver app)\n";
			}
			else
			{
				report << L"  driver pose: no Assetto Corsa install found to borrow one from\n";
			}
			if (m_HaveCameras)
			{
				const float SCALE = 0.01f;
				const float lift = m_Geometry.groundKnown ? -m_Geometry.groundY : 0.0f;

				report << L"\nCameras, as Automation gives them (metres, body space):\n";
				report << L"  driver  x " << m_DriverCam.x * SCALE
					<< L"  y " << m_DriverCam.y * SCALE + lift
					<< L"  z " << m_DriverCam.z * SCALE
					<< L"   fov " << m_DriverFov << L"\n";
				if (m_BonnetCamFromEye)
				{
					report << L"  bonnet  NONE GIVEN - placed from the driver's eye instead, "
						L"0.94 m ahead of it and 0.37 m below, which is where the library's "
						L"124 cars put theirs\n";
				}

				report << L"  bonnet  x " << m_BonnetCam.x * SCALE
					<< L"  y " << m_BonnetCam.y * SCALE + lift
					<< L"  z " << m_BonnetCam.z * SCALE
					<< L"   fov " << m_BonnetFov << L"\n";

				if (m_CameraDatumFix != 0.0f)
				{
					report << L"  both RAISED " << m_CameraDatumFix
						<< L" m into the vertices' frame: they are fixture-list points, and this car's "
						L"datum gap (" << m_AlignmentResidual << L" cm) is not cancelled by a body "
						L"offset (" << m_BodyOffsetY << L" cm)\n";
				}
			}
			else
			{
				report << L"\nCameras: Automation did not supply any\n";
			}
			report << L"Front tyre, same space:\n";

			if (m_TyreMeasured)
			{
				report << L"  Y " << m_TyreMinY << L" to " << m_TyreMaxY << L"\n";
				report << L"  diameter " << m_TyreDiameter << L" (measured height "
					<< (m_TyreMaxY - m_TyreMinY) << L")\n";
			}
			else
			{
				report << L"  no tyre mesh arrived\n";
			}

			report << L"\nWhole car, from the preview camera (includes fixtures):\n";
			report << L"  Y " << m_CarBounds.minY << L" to " << m_CarBounds.maxY << L"\n";

			report << L"\nGround:\n";
			report << L"  datum from " << (m_GroundFromTyreMatrix
				? L"the TYRE's matrix (a wheel radius below the axle centre) - the "
				  L"one source every car has"
				: (m_GroundFromHub
				? L"the brake hub (a wheel radius below the axle centre)"
				: (m_GroundFromHubMatrix
					? L"the brake hub's MATRIX - no brake meshes were sent, which is what "
					  L"custom suspension does"
					: L"the preview camera box")))  << L"\n";

			//IS THE RAKE IN THE MATRICES? This is the question the ground datum never asks.
			//
			//The datum picks ONE axle and lifts the whole body by it, which is only right if
			//both axles want the same lift. Automation's own car file carries a per-axle ride
			//height - one truck reads front 8, rear 16 where every normal car reads the same
			//number twice - so some cars are genuinely raked and a single lift flattens them.
			//
			//If the two candidates below differ, the rake is already in the wheel matrices and
			//can be taken from them. If they agree, it is not, and it has to come from the car
			//file instead. Printed per axle so that is answerable without another guess.
			for (int axle = 0; axle < 2; axle++)
			{
				if (!m_WheelMatrixKnown[axle])
				{
					continue;
				}

				const float radius = axle == 0 ? m_Geometry.wheelRadiusFront
					: m_Geometry.wheelRadiusRear;

				report << (axle == 0 ? L"  front" : L"  rear ")
					//INDEX 1, NOT 13. m_TyreMatrix is a POSITION in metres, three floats;
					//m_CornerMatrix is the sixteen-float one. Reading [13] ran off the end
					//of it and printed 3.35 and 0, which are not this car's anything.
					<< L" hub y " << m_TyreMatrix[axle][1]
					<< L"  radius " << radius
					<< L"  ground would be " << (m_TyreMatrix[axle][1] - radius) << L"\n";
			}

			if (m_RakeFront < -900.0f)
			{
				report << L"  rake sliders: NOT FOUND in the api - looked under TrimInfo, CarInfo and SuspensionDetails\n";
			}
			else
			{
				report << L"  rake sliders: front " << m_RakeFront << L"  rear "
					<< m_RakeRear << L"  difference " << (m_RakeRear - m_RakeFront) << L"\n";
				report << L"  rake applied: slider " << m_RakeSliderHeight
					<< L" m + tyre " << TyreRakeHeight()
					<< L" m (ground under the front tyre less ground under the rear; radii differ by "
					<< (m_Geometry.wheelRadiusRear - m_Geometry.wheelRadiusFront)
					<< L" m) = " << (m_RakeApplied * 57.29578f) << L" deg nose down\n";
			}

			if (m_Geometry.groundKnown)
			{
				report << L"  y = " << m_Geometry.groundY
					<< L", so the body is lifted by " << -m_Geometry.groundY << L"\n";
				report << L"  body floor ends up " << (m_ModelMinY - m_Geometry.groundY)
					<< L" above the road\n";
				report << L"  roof ends up " << (m_ModelMaxY - m_Geometry.groundY) << L" above the road\n";

				//Automation's Height is the body's own span, not a road-to-roof figure, so
				//these two should agree. If they ever stop agreeing, something upstream moved.
				report << L"\nCheck - body span " << (m_ModelMaxY - m_ModelMinY)
					<< L" against Automation's quoted height " << m_Geometry.carHeight << L"\n";
			}
			else
			{
				report << L"  NOT FOUND - the body was left where Automation put it.\n";
				report << L"  car height was " << m_Geometry.carHeight << L"\n";

				//WHY each route declined. "NOT FOUND" on its own has cost real time: every
				//route below needs the wheel radius, so a radius that never arrived silently
				//disables all of them and the body is left wherever Automation had it.
				report << L"  why: wheel radius front " << m_Geometry.wheelRadiusFront
					<< L" (every route needs this above 0.05)\n";
				report << L"       tyre matrix known " << (m_WheelMatrixKnown[0] ? 1 : 0)
					<< L", hub matrix known " << (m_CornerMatrixKnown[0][0] ? 1 : 0)
					<< L", body offset Y " << m_BodyOffsetY << L" cm\n";

				if (m_WheelMatrixKnown[0])
				{
					report << L"       from tyre matrix: axle "
						<< (m_TyreMatrix[0][1] - m_BodyOffsetY * 0.01f) << L", candidate "
						<< (m_TyreMatrix[0][1] - m_BodyOffsetY * 0.01f
							- m_Geometry.wheelRadiusFront) << L"\n";
				}

				if (m_CornerMatrixKnown[0][0])
				{
					report << L"       from hub matrix:  axle "
						<< (m_CornerMatrix[0][0][13] * 0.01f - m_BodyOffsetY * 0.01f)
						<< L", candidate "
						<< (m_CornerMatrix[0][0][13] * 0.01f - m_BodyOffsetY * 0.01f
							- m_Geometry.wheelRadiusFront) << L"\n";
				}

				report << L"       accepted only within +/- the larger of the wheel radius and "
					L"the car height, either side of the origin\n";
			}

			//THE TANK, IN BOTH SETS OF LITRES. A car on anything but petrol carries a capacity
			//in car.ini that is not the one typed on the page, and this is where that is said
			//out loud rather than left to be noticed in game.
			if (m_FuelVolumeScale < 0.999f || m_FuelVolumeScale > 1.001f)
			{
				report << L"\n  fuel: the tank of " << m_FuelTankLitres
					<< L" litres is written as " << (m_FuelTankLitres * m_FuelVolumeScale)
					<< L" of AC's, which weigh 0.75 kg each - "
					<< (m_FuelTankLitres * m_FuelVolumeScale * 0.75f)
					<< L" kg either way, which is the point. This fuel is "
					<< m_FuelVolumeScale << L" times as dense as AC's own\n";
			}

			report << L"\nWhat the physics expects:\n";
			report << L"  ride height  " << m_Geometry.rideHeight << L"\n";
report << L"  wheelbase    " << m_Geometry.wheelbase << L"\n";

			//WHAT THE WHEELS THEMSELVES SAID, accepted or not. This used to print only the
			//figure that won, so a measurement thrown out by the sanity band left no trace
			//at all and the car simply had the wrong wheelbase for no visible reason.
			if (m_WheelbaseMeasured > 0.0f)
			{
				report << L"    tyre matrices measured " << m_WheelbaseMeasured << L" m - "
					<< (m_WheelbaseTaken
						? L"TAKEN"
						: L"REJECTED as under 0.5 m, Automation's figure kept")
					<< L"\n";
			}
			report << L"  axles at +/- " << m_Geometry.wheelbase * 0.5f << L" from the model origin\n";
			report << L"  CG height    " << m_Geometry.cgHeight << L"\n";

			//WRITTEN ONCE, AS UTF-8, rather than streamed straight into the file.
			//
			//The report used to be a std::wofstream in the default "C" locale, and that cannot
			//encode anything past ASCII. The first accented character it met - in a car name, a
			//material, a user name inside the export path - set its fail bit, and every line
			//after that was silently dropped, leaving a report that simply stopped. That got
			//worse once image failures began listing full file paths near the top of it.
			//
			//A wide string stream stores wide characters as they are and cannot fail on any of
			//them; ToUtf8 then encodes the whole thing. Text mode is kept deliberately, so the
			//file keeps the CRLF line endings it always had - UTF-8 never puts a newline byte
			//inside a character, so the translation cannot touch one.
			const std::string reportBytes = ToUtf8(report.str());
			std::ofstream reportFile((m_ExportDirectory + L"\\geometry_report.txt").c_str());

			if (reportFile.is_open())
			{
				reportFile.write(reportBytes.data(), (std::streamsize)reportBytes.size());
			}
		}
	}

	//The stamp map, written out whole so its four cut-out layers can be looked at directly.
	//Which layer holds the body's holes has been inferred three times from how materials
	//behaved; one glance at the texture settles it. AC ignores stray files at the car root.
	if (m_Model.stampTexture)
	{
		AuExpImage::SaveImageFile(m_Model.stampTexture, m_ExportDirectory.c_str());
	}


	FlushPendingFiles();

	//An empty sfx folder, on purpose. Automation has no audio to export and an FMOD bank
	//is not something that can be synthesised, so the car ships without sound - but
	//Content Manager classes missing sound as a CRITICAL fault and offers to repair it,
	//and its repair throws DirectoryNotFoundException if this folder does not exist at
	//all. Creating it empty is what lets that repair run.
	//Filling it is done EARLIER, next to the driver pose, so the report can describe what
	//happened - see the note there. This only guarantees the folder exists.
	CreateDirectory((m_ExportDirectory + L"\\sfx").c_str(), nullptr);

	//MAKE THE FOLDER LOOK AS NEW AS IT IS.
	//
	//Windows stamps a directory's modified time when an entry is ADDED, REMOVED OR RENAMED
	//inside it - not when a file's contents are rewritten. Every re-export overwrites the
	//same files in place and creates nothing new, so the folder kept the date of the FIRST
	//export forever. Sorting by "Date modified" in Explorer then hides the car that was just
	//exported somewhere down the list; one folder here was a week out of date while its
	//contents were minutes old.
	//
	//So the timestamp is set explicitly, once, at the end. Nothing else can fix it: the
	//files themselves are already correct, and it is the folder Explorer sorts on.
	TouchDirectory(m_ExportDirectory.c_str());
}


//Set a directory's modified time to now.
//
//A directory needs FILE_FLAG_BACKUP_SEMANTICS to open at all - without it CreateFile fails
//on anything that is not a file - and only FILE_WRITE_ATTRIBUTES access, which works even
//while other handles are open. Failure is ignored on purpose: a stale timestamp is a
//nuisance and nothing more, and an export that already succeeded must not be reported as
//having failed over one.
void AuExpManager::TouchDirectory(const wchar_t* path)
{
	HANDLE handle = CreateFileW(path, FILE_WRITE_ATTRIBUTES,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
		OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);

	if (handle == INVALID_HANDLE_VALUE)
	{
		return;
	}

	FILETIME now;
	GetSystemTimeAsFileTime(&now);

	//Written time and accessed time, but NOT created - when the car was first exported is
	//worth keeping, and it is the one date here that cannot be recovered once overwritten.
	SetFileTime(handle, nullptr, &now, &now);
	CloseHandle(handle);
}


//Replaces every @@BRAND:<model>@@ the Lua left behind with the manufacturer. The Lua
//cannot know it - CarInfo has no company field - so it comes from the Brand setting,
//whose default is the [PlayerName] wildcard. The model name inside the token is only a
//fallback: if the setting is blank, the company is whatever precedes the model in the
//full car name.
std::string AuExpManager::ResolveBrandTokens(const char* buffer, int bufferSize) const
{
	std::string text(buffer, (size_t)bufferSize);

	//@@RANGE:<km per litre>@@ - HOW FAR THE CAR GOES ON A TANK, in kilometres.
	//
	//`ui_car.json` carried a hardcoded `"range": 0`, which is what Content Manager shows on the
	//car page. It is the one spec on that page the script cannot work out on its own: the
	//consumption is Automation's (`Results.Economy`, already written into fuel_cons.ini) but the
	//TANK is measured on this side, from the body, and only reaches the script as a token.
	//
	//So the script sends the consumption in and gets the product back. Rounded to a whole number
	//of kilometres because that is how the library states it - of 205 cars carrying the field,
	//144 hold an integer and the rest a string, and the numbers run 63 to 1234 with a median of
	//135.
	//
	//AN ELECTRIC CAR GETS ONE TOO, and it is honest in AC's terms rather than in the real world's:
	//AC stores the charge in the fuel tank and burns it against this same figure, so the number
	//shown is the distance the car will actually cover in the sim. It is not a real EV range -
	//Automation's economy is the combustion engine's - but it does match what the car does.
	{
		const std::string open = "@@RANGE:";
		size_t at = text.find(open);

		while (at != std::string::npos)
		{
			const size_t from = at + open.size();
			const size_t to = text.find("@@", from);

			if (to == std::string::npos)
			{
				break;
			}

			const double perLitre = atof(text.substr(from, to - from).c_str());
			double km = perLitre * (double)m_FuelTankLitres;

			//A car whose consumption or tank did not survive gets nothing rather than a zero
			//dressed up as a measurement.
			if (!(km > 0.0))
			{
				km = 0.0;
			}

			char buffer2[32];
			sprintf_s(buffer2, "%.0f", km);

			text.replace(at, to + 2 - at, buffer2);
			at = text.find(open, at);
		}
	}

	const std::string opening = "@@BRAND:";
	const std::string closing = "@@";

	//The names are wide; the file is UTF-8
	std::string brandSetting = ToUtf8(m_Brand);
	std::string carName = ToUtf8(m_CarName);

	size_t start = text.find(opening);

	while (start != std::string::npos)
	{
		size_t modelStart = start + opening.size();
		size_t end = text.find(closing, modelStart);

		if (end == std::string::npos)
		{
			break;
		}

		std::string model = text.substr(modelStart, end - modelStart);
		std::string brand = brandSetting;

		if (brand.empty() && !model.empty() && !carName.empty())
		{
			size_t modelPos = carName.find(model);

			if (modelPos != std::string::npos && modelPos > 0)
			{
				brand = carName.substr(0, modelPos);
			}
		}

		while (!brand.empty() && (brand[brand.size() - 1] == ' ' || brand[brand.size() - 1] == '\t'))
		{
			brand.erase(brand.size() - 1);
		}

		if (brand.empty())
		{
			brand = "Automation";
		}

		//JSON, so a quote or a backslash in a company name has to survive as text
		std::string escaped;

		for (size_t i = 0; i < brand.size(); i++)
		{
			if (brand[i] == '"' || brand[i] == '\\')
			{
				escaped += '\\';
			}

			escaped += brand[i];
		}

		text.replace(start, end + closing.size() - start, escaped);

		start = text.find(opening, start + escaped.size());
	}

	return text;
}

void AuExpManager::SaveMesh(const AuCarExpMesh* mesh, const wchar_t* name)
{
	if (!mesh)
	{
		return;
	}

	std::wstring filename = m_ExportDirectory + L"\\";
	filename += name;

	if (m_MeshNameCounts.find(name) != m_MeshNameCounts.end())
	{
		m_MeshNameCounts[name]++;

		wchar_t buf[16];
		_itow_s(m_MeshNameCounts[name], buf, 10);

		filename += L"_";
		filename += buf;
	}
	else
	{
		m_MeshNameCounts[name] = 0;
	}

	filename += L".obj";

	AuExpMesh::SaveMeshFile(mesh, filename.c_str());
}

//Writes one file handed over by the Lua. The name may contain forward slashes, which
//become subdirectories - an AC car is a folder structure, not a flat list.
void AuExpManager::SaveLuaFile(const wchar_t* name, const char* buffer, int bufferSize)
{
	if (!name || !buffer || bufferSize <= 0)
	{
		return;
	}

	//RECORDED BEFORE ANYTHING ELSE HAPPENS TO IT, because the script's output leaves this
	//function by two different doors - held back in m_PendingFiles if it carries a @@GEO@@
	//token, written straight out if it does not - and the only question worth asking later is
	//whether the script produced it at all.
	m_LuaFilesProduced.insert(name);

	//THE FIXTURE TYPES IN ORDER, the other half of resolving a `~prop:` marker. Consumed like
	//the geometry channel and never written out.
	if (wcsstr(name, L"__exporter_fixtures") != nullptr)
	{
		const std::string text(buffer, (size_t)bufferSize);
		size_t at = 0;

		m_FixtureTypeList.clear();

		while (at < text.size())
		{
			size_t end = text.find('\n', at);

			if (end == std::string::npos)
			{
				end = text.size();
			}

			std::string line = text.substr(at, end - at);

			while (!line.empty() && (line[line.size() - 1] == '\r' || line[line.size() - 1] == ' '))
			{
				line.erase(line.size() - 1);
			}

			if (!line.empty())
			{
				m_FixtureTypeList.push_back(line);
			}

			at = end + 1;
		}

		return;
	}

	//The Lua's private channel to the model writer. Consumed here, never written out.
	if (wcsstr(name, L"__exporter_geometry") != nullptr)
	{
		ReadGeometry(std::string(buffer, (size_t)bufferSize));
		return;
	}

	//NO DRIVER: WRITE THE FILE, POINT IT AT A MODEL THAT IS NOT THERE.
	//
	//Two things had to be learned the hard way and neither is guessable from the installed
	//fleet, because every car in it ships a real driver:
	//
	//  - a MISSING driver3d.ini does not remove the driver. AC substitutes a default one,
	//    and with no driver_base_pos.knh to pose it, it lies flat across the car.
	//  - a driver3d.ini naming a MISSING MODEL does remove it, completely.
	//
	//The detail below is what makes this work; see it for what was tried before.
	//
	//(This test lives here rather than in FlushPendingFiles, where it was first put: a file
	//is only held back there when it carries a @@GEO:...@@ token, and this one carries none,
	//so it went straight out and never met the check. Every file passes through here.)
	if (!m_ExportDriver && wcsstr(name, L"driver3d.ini") != nullptr)
	{
		//AN INVISIBLE DRIVER MODEL THE USER ALREADY HAS, which is the route the six failures
		//below pointed at and it turns out not to need building.
		//
		//`content/driver/` is SHARED between every car - a car names a model, it does not carry
		//one - so pointing at one redistributes nothing whatever. That is the same ground the
		//driver POSE and the sound BANK already stand on: read from the user's own install at
		//export time, never shipped.
		//
		//`invisible.kn5` is a community driver that is the stock model with transparent
		//textures. Parsed here against `driver.kn5`: 11282 triangles to its 11632, 8 meshes to
		//9, the same `DRIVER:HELMET_*` node names and the same shader set. So it is a REAL
		//driver as far as AC is concerned - it loads, it is posed by driver_base_pos.knh, and
		//it simply does not draw. That is the part `NAME=__no_driver` could never do, because a
		//model that fails to load leaves AC to substitute its own.
		//
		//IF THE RECIPIENT DOES NOT HAVE IT the car degrades to exactly what it does today - the
		//named model is missing, so the seat empties in the showroom and AC substitutes a driver
		//on track. No worse than before, and no error.
		bool haveInvisible = false;

		{
			std::vector<std::wstring> roots;
			FindAcRoots(roots);

			for (size_t i = 0; i < roots.size() && !haveInvisible; i++)
			{
				const std::wstring path = roots[i] + L"\\content\\driver\\invisible.kn5";

				const DWORD attributes = GetFileAttributesW(path.c_str());

				haveInvisible = (attributes != INVALID_FILE_ATTRIBUTES)
					&& !(attributes & FILE_ATTRIBUTE_DIRECTORY);
			}
		}

		if (haveInvisible)
		{
			m_DriverHiddenBy = L"content/driver/invisible.kn5, which is installed here";

			static const char* const invisible =
				"; Generated by the Automation Assetto Corsa exporter " ACEXPORTER_VERSION_STRING "\r\n"
				"; No driver requested. This names `invisible`, a driver model made of\r\n"
				"; transparent textures, found in this machine's content/driver folder.\r\n"
				";\r\n"
				"; content/driver is SHARED between all cars, so nothing is redistributed -\r\n"
				"; the car only names the model, the same way it names a driver normally.\r\n"
				";\r\n"
				"; Unlike naming a model that does not exist, this one LOADS, so the driver\r\n"
				"; is hidden ON TRACK as well as in the showroom.\r\n"
				";\r\n"
				"; If whoever you share this car with does not have invisible.kn5, the model\r\n"
				"; is simply missing and the car behaves as it would have anyway: empty seat\r\n"
				"; in the showroom, Assetto Corsa's own driver on track.\r\n"
				"\r\n"
				"[MODEL]\r\n" "NAME=invisible\r\n" "POSITION=0,0,0\r\n"
				;

			WriteExportFile(name, invisible, (int)strlen(invisible));
			return;
		}

		//NO INVISIBLE MODEL INSTALLED, so this falls back to what it did before.
		//THE DRIVER CANNOT BE HIDDEN ON TRACK. THIS DOES WHAT CAN BE DONE, WHICH IS THE SHOWROOM.
		//
		//Six approaches have been tried and every one of them fails on track:
		//
		//  1. omit driver3d.ini entirely      AC substitutes a default driver
		//  2. [HIDE_OBJECT_n] on the model    it names meshes, not nodes
		//  3. the same, naming all nine of driver.kn5's meshes
		//  4. those nine as CSP's [DRIVER3D_HIDE_OBJECT_10n] in ext_config.ini
		//  5. NAME= a model that does not exist   works in the SHOWROOM only
		//  6. NAME=driver with POSITION=0,-10,0   nothing at all; AC ignores the offset
		//
		//THIS FILE BRIEFLY SHIPPED NUMBER SIX, and that was a regression rather than progress:
		//five at least emptied the seat in the showroom, and six does not even do that. It was
		//written on the reasoning that a model which actually LOADS would be positioned by the
		//file that loaded it. That reasoning is sound and the result still did not work, which is
		//the whole lesson - it was believed because it was plausible, not because it was tested.
		//
		//So this is back to number five. It is half an answer and the half it gets is the one
		//worth having: the showroom is where previews and screenshots come from. On track the
		//driver appears, and nothing in driver3d.ini can stop it - across the 134 files installed
		//here the only keys that ever appear are NAME, POSITION and the shift-animation set. There
		//is no SCALE and no hide.
		//
		//The remaining route is shipping a genuine invisible driver model. Nothing Kunos-derived
		//may be redistributed, so it has to be built rather than copied.
		m_DriverHiddenBy = L"a model name that does not exist - SHOWROOM ONLY";

		static const char* const hidden =
			"; Generated by the Automation Assetto Corsa exporter " ACEXPORTER_VERSION_STRING "\r\n"
			"; No driver requested. This names a driver model that deliberately does not\r\n"
			"; exist, which empties the seat IN THE SHOWROOM.\r\n"
			";\r\n"
			"; ON TRACK THE DRIVER STILL APPEARS. Assetto Corsa substitutes its own and\r\n"
			"; driver3d.ini has no key that prevents it - there is no SCALE, no hide, and a\r\n"
			"; large POSITION offset is ignored. This is a known limitation, not a mistake\r\n"
			"; in this file.\r\n"
			";\r\n"
			"; Do NOT delete this file to get the same effect - without it AC substitutes a\r\n"
			"; default driver in the showroom too, so you would lose the half that works.\r\n"
			"\r\n"
			"[MODEL]\r\n" "NAME=__no_driver\r\n" "POSITION=0,0,0\r\n"
			;

		WriteExportFile(name, hidden, (int)strlen(hidden));
		return;
	}

	//THE BENCHMARK COMPOUND IS CUT HERE RATHER THAN NOT WRITTEN THERE.
	//
	//The script has no way to see a checkbox, so it always builds the second compound and
	//this removes it again. tyres.ini is cut at a marker the script leaves rather than at
	//a section name, so the two ends of the contract are explicit and reordering the file
	//cannot silently change what gets removed.
	//
	//ai_tyres.ini exists ONLY to fence the AI off the benchmark tyre, so it goes with it.
	if (!m_ExportBenchmarkTyre)
	{
		if (wcsstr(name, L"tyres_thermal_std.lut") != nullptr ||
			wcsstr(name, L"tyres_wear_std.lut") != nullptr ||
			wcsstr(name, L"ai_tyres.ini") != nullptr)
		{
			return;
		}

		if (wcsstr(name, L"tyres.ini") != nullptr)
		{
			std::string text(buffer, (size_t)bufferSize);
			const size_t cut = text.find(
				"; ==== standard benchmark compound");

			if (cut != std::string::npos)
			{
				text.erase(cut);
				SaveLuaFile(name, text.c_str(), (int)text.size());
				return;
			}
		}
	}

	//Anything carrying a @@GEO:...@@ placeholder needs numbers the script cannot reach -
	//the car's real outside dimensions and how high its floor sits - so it is held back
	//and written once the meshes have arrived. Whether this callback runs before or after
	//the bounding box is captured is not documented, and deferring makes it not matter.
	{
		const std::string text(buffer, (size_t)bufferSize);

		//@@GEODIV: counts too. aero.ini only ever got through because it carries @@GEO: as well;
		//the fuel needle's step is a lone GEODIV and would have been written out unresolved.
		if (text.find("@@GEO:") != std::string::npos
			|| text.find("@@GEODIV:") != std::string::npos)
		{
			m_PendingFiles.push_back(std::make_pair(std::wstring(name), text));
			return;
		}
	}

	WriteExportFile(name, buffer, bufferSize);
}

//Puts one file into the export folder, creating the directories on the way. Shared by the
//immediate path above and by the deferred one, so both normalise and sandbox identically.
void AuExpManager::WriteExportFile(const wchar_t* name, const char* buffer, int bufferSize)
{
	std::wstring relative = name;

	//Normalise separators and strip anything that would climb out of the export folder
	for (size_t i = 0; i < relative.size(); i++)
	{
		if (relative[i] == L'/')
		{
			relative[i] = L'\\';
		}
	}

	if (relative.find(L"..") != std::wstring::npos)
	{
		return;
	}

	std::wstring fullPath = m_ExportDirectory + L"\\" + relative;

	//Create every directory along the way, but not the file itself
	size_t slashPos = fullPath.find(L'\\', m_ExportDirectory.size() + 1);

	while (slashPos != std::wstring::npos)
	{
		CreateDirectory(fullPath.substr(0, slashPos).c_str(), nullptr);
		slashPos = fullPath.find(L'\\', slashPos + 1);
	}

	//Binary, so a \r\n written by the Lua stays as it is rather than having the \n
	//expanded into a second \r\n
	FILE* file = nullptr;

	if (_wfopen_s(&file, fullPath.c_str(), L"wb") != 0 || !file)
	{
		return;
	}

	NoteWritten(relative);

	//Only the UI file carries placeholders, and it is small, so the copy costs nothing
	if (relative.find(L"ui_car.json") != std::wstring::npos)
	{
		std::string resolved = ResolveBrandTokens(buffer, bufferSize);

		fwrite(resolved.c_str(), 1, resolved.size(), file);
	}
	else
	{
		fwrite(buffer, 1, (size_t)bufferSize, file);
	}

	fclose(file);
}

AuCarExpErrorCode AuExpManager::GetExportDirectory(std::wstring& ExportDirectory) const
{
	TCHAR path[MAX_PATH];

	//get the user's documents directory:
	if (SHGetFolderPathW(0, CSIDL_MYDOCUMENTS, 0, SHGFP_TYPE_CURRENT, path) == S_OK)
	{
		ExportDirectory = path;
		ExportDirectory += L"\\Assetto Corsa Export";
	}

	else
	{
		return AuCarExpErrorCode_CouldNotObtainOutputPathFatal;
	}
	
	return AuCarExpErrorCode_Success;
}
