#include "stdafx.h"

#include "Kn5Writer.h"

#include <objidl.h>
#include <gdiplus.h>
#pragma comment(lib,"gdiplus.lib")

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>
#include <string>

//The props a `~prop:` marker can name. Declared in the header; the table lives here because a
//static array member cannot carry its initialiser in-class. See the header for why it is shared.
const AuExpKn5::PropSlot AuExpKn5::PropSlots[AuExpKn5::PropSlotCount] =
{
	{ "PROP_RPM",     "ARROW_RPM"   },
	{ "PROP_SPEED",   "ARROW_SPEED" },
	{ "PROP_FUEL",    "ARROW_FUEL"  },
	{ "PROP_WATER",   "ARROW_WATER" },
	{ "PROP_TURBO",   "ARROW_TURBO" },
	{ "PROP_OIL",     "ARROW_OIL"   },
	{ "PROP_SPINRPM", "SPIN_RPM"    },
	{ "PROP_SPINFAN", "SPIN_FAN"    },

	//MORE THAN ONE OF EACH SPINNER, because a car can name several and used to get one.
	//The Rolypoly names two `rpmspin` fixtures; both resolved onto this single SPIN_RPM slot,
	//so the second quietly replaced the first and only one of the two ever turned. The first of
	//each kind keeps its plain name so nothing already working is renamed.
	{ "PROP_SPINRPM2", "SPIN_RPM_2" },
	{ "PROP_SPINRPM3", "SPIN_RPM_3" },
	{ "PROP_SPINRPM4", "SPIN_RPM_4" },
	{ "PROP_SPINRPM5", "SPIN_RPM_5" },
	{ "PROP_SPINRPM6", "SPIN_RPM_6" },
	{ "PROP_SPINFAN2", "SPIN_FAN_2" },
	{ "PROP_SPINFAN3", "SPIN_FAN_3" },
	{ "PROP_SPINFAN4", "SPIN_FAN_4" },
	{ "PROP_SPINFAN5", "SPIN_FAN_5" },
	{ "PROP_SPINFAN6", "SPIN_FAN_6" },

	//THE ACTIVE WING, which is not a spinner and not a gauge: it holds a position that AC
	//chooses from the wing's aerodynamic angle, through wing_animations.ini and a .ksanim
	//written beside the model. It gets a slot here for the same reason as the others - so the
	//fixture's mesh is lifted out of BODY into a node of its own that something can turn.
	{ "PROP_WING",    "ACTIVE_WING" },

	//WHAT THE PARKING BRAKE MOVES. BeamNG reads `parkingbrake` off a marker and turns the part
	//with the lever; on the bus this was reported against, the six markers are its three pairs
	//of DOORS, which is the whole point of putting a marker on that function. AC has no such
	//channel - vanilla can turn a node from rpm, speed, fuel, water, oil and boost and nothing
	//else - so these are driven by extension/handbrake.lua, the way the dash lamps already are.
	//
	//EIGHT, because a bus has six leaves and a mirrored fixture claims two slots at once.
	{ "PROP_PBRAKE",  "PBRAKE"      },
	{ "PROP_PBRAKE2", "PBRAKE_2"    },
	{ "PROP_PBRAKE3", "PBRAKE_3"    },
	{ "PROP_PBRAKE4", "PBRAKE_4"    },
	{ "PROP_PBRAKE5", "PBRAKE_5"    },
	{ "PROP_PBRAKE6", "PBRAKE_6"    },
	{ "PROP_PBRAKE7", "PBRAKE_7"    },
	{ "PROP_PBRAKE8", "PBRAKE_8"    },
};


//A .ksanim, which is how AC moves a part it does not spin.
//
//THE FORMAT, read off the library rather than guessed. `wing_gas.ksanim` on the ad_sodi_rt10 is
//4026 bytes: a 4-byte version, a 4-byte node count, then per node a length-prefixed name, a frame
//count, and the frames. 26 bytes of header for its 10-character name leaves 4000 for 100 frames,
//so a frame is exactly 40 bytes - ten floats.
//
//WHICH TEN took one wrong guess. Read as position-then-quaternion the rotations came out with a
//length of 1.212, which is not a rotation at all. Read the other way round - QUATERNION FIRST,
//then position, then scale - every frame in that file is a unit quaternion to five decimals, and
//the three constant floats that follow land at (-0.07, 0.172, 0.66), which is where a pedal sits
//in a cockpit. That is the layout:
//
//    int32   version = 2
//    int32   node count
//      int32 name length, the name, int32 frame count
//      frames x { float4 quat(x,y,z,w) ; float3 position ; float3 scale }
//
//EVERY FRAME CARRIES THE WHOLE LOCAL TRANSFORM, not a delta - which is why this has to be written
//here rather than by the script. The position and the resting orientation are the node's own, and
//only this function knows them: they are the basis and pivot that WriteTurningDummy is about to
//use, worked out from the fixture's placement a few lines above.
//THE RESTING POSE IS NOT FRAME ZERO, and assuming it was is what made the first attempt sit
//wrong. AC plays this animation from the WING'S ANGLE mapped across the MIN..MAX in
//wing_animations.ini, and the angle at rest is not MIN: the range is -10 (throttle) to +20
//(braking) and rest is 0, a third of the way along. So frame zero is the THROTTLE pose, the
//animation has to be built with the part already deflected backwards at its start, and the frame
//that comes out unrotated is the one `restFraction` points at.
//
//    angle(t) = (t - restFraction) * swingDegrees
//
//which is zero at rest by construction, spans `swingDegrees` end to end, and needs no agreement
//with the ini beyond the one number both are derived from.
static bool WriteKsAnim(const std::wstring& path, const char* nodeName,
	const float bx[3], const float by[3], const float bz[3],
	const float position[3], float swingDegrees, float restFraction, int frames)
{
	if (frames < 2)
	{
		frames = 2;
	}

	std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);

	if (!out)
	{
		return false;
	}

	const int version = 2;
	const int nodes = 1;
	const int nameLength = (int)strlen(nodeName);

	out.write((const char*)&version, 4);
	out.write((const char*)&nodes, 4);
	out.write((const char*)&nameLength, 4);
	out.write(nodeName, nameLength);
	out.write((const char*)&frames, 4);

	for (int f = 0; f < frames; f++)
	{
		//ROTATION ABOUT THE NODE'S OWN Z, because that is the axis the frame was built around -
		//FrameAboutZ put the marker's axis there, and AC turns every other prop on this car
		//about the same one. Composed as basis-then-spin so the wing hinges from where it sits.
		const float t = (float)f / (float)(frames - 1);
		const float angle = swingDegrees * (t - restFraction) * 3.14159265358979f / 180.0f;
		const float c = cosf(angle);
		const float sn = sinf(angle);

		//The rotated basis, column by column. Z is the hinge and does not move.
		float m[3][3];

		for (int r = 0; r < 3; r++)
		{
			m[r][0] = bx[r] * c + by[r] * sn;
			m[r][1] = -bx[r] * sn + by[r] * c;
			m[r][2] = bz[r];
		}

		//Matrix to quaternion, branching on the largest diagonal term. The naive w-first form
		//divides by something near zero at half a turn, and a wing that opens 60 degrees is not
		//far enough from that to risk it.
		float q[4];
		const float trace = m[0][0] + m[1][1] + m[2][2];

		if (trace > 0.0f)
		{
			float k = sqrtf(trace + 1.0f) * 2.0f;
			q[3] = 0.25f * k;
			q[0] = (m[2][1] - m[1][2]) / k;
			q[1] = (m[0][2] - m[2][0]) / k;
			q[2] = (m[1][0] - m[0][1]) / k;
		}
		else if (m[0][0] > m[1][1] && m[0][0] > m[2][2])
		{
			float k = sqrtf(1.0f + m[0][0] - m[1][1] - m[2][2]) * 2.0f;
			q[3] = (m[2][1] - m[1][2]) / k;
			q[0] = 0.25f * k;
			q[1] = (m[0][1] + m[1][0]) / k;
			q[2] = (m[0][2] + m[2][0]) / k;
		}
		else if (m[1][1] > m[2][2])
		{
			float k = sqrtf(1.0f + m[1][1] - m[0][0] - m[2][2]) * 2.0f;
			q[3] = (m[0][2] - m[2][0]) / k;
			q[0] = (m[0][1] + m[1][0]) / k;
			q[1] = 0.25f * k;
			q[2] = (m[1][2] + m[2][1]) / k;
		}
		else
		{
			float k = sqrtf(1.0f + m[2][2] - m[0][0] - m[1][1]) * 2.0f;
			q[3] = (m[1][0] - m[0][1]) / k;
			q[0] = (m[0][2] + m[2][0]) / k;
			q[1] = (m[1][2] + m[2][1]) / k;
			q[2] = 0.25f * k;
		}

		const float scale[3] = { 1.0f, 1.0f, 1.0f };

		out.write((const char*)q, 16);
		out.write((const char*)position, 12);
		out.write((const char*)scale, 12);
	}

	return out.good();
}


//Lives in Image.cpp
int GetEncoderClsid(const WCHAR* format, CLSID* pClsid);

namespace
{
	//Small append-only binary buffer. kn5 is little-endian throughout, which is what we
	//are already writing on, so the ints and floats go out as they sit in memory.
	class Buffer
	{
	public:

		void Byte(unsigned char value)
		{
			m_Data.push_back(value);
		}

		void Int(int value)
		{
			Raw(&value, sizeof(value));
		}

		void Short(short value)
		{
			Raw(&value, sizeof(value));
		}

		void Float(float value)
		{
			Raw(&value, sizeof(value));
		}

		//Length-prefixed UTF-8, which is how every string in the format is stored
		void String(const char* text)
		{
			const size_t length = strlen(text);

			Int((int)length);
			Raw(text, length);
		}

		//Row major, translation in elements 12 to 14 - confirmed by reading the wheel
		//dummies out of a working car and getting back its track and wheelbase
		void Matrix(float x, float y, float z, bool halfTurn = false)
		{
			//A HALF TURN ABOUT Y, when a node has to spin the OPPOSITE WAY to normal.
			//
			//AC turns STEER_HR by steering input about the node's own axis, and there is no
			//setting that reverses it. Turning the node's basis around instead does: its axis
			//now points the other way in the world, so the same input winds the wheel the
			//other way. Some cars really are built with the wheel geared backwards - it is
			//wrong in Automation and in BeamNG too, and is meant to be - and this is how the
			//car's own `~prop:` marker says so, through the sign of its rotation axis.
			const float d = halfTurn ? -1.0f : 1.0f;

			const float values[16] =
			{
				d,    0.0f, 0.0f, 0.0f,
				0.0f, 1.0f, 0.0f, 0.0f,
				0.0f, 0.0f, d,    0.0f,
				x,    y,    z,    1.0f
			};

			Raw(values, sizeof(values));
		}

		//A NODE WITH ITS OWN ORIENTATION, for anything AC turns.
		//
		//AC rotates a node about its LOCAL Z. Read off the fleet: every stock STEER_HR has its
		//X along the car's lateral axis and its Y and Z rotated together in the YZ plane, which
		//is a wheel tilted back on its column - and the Z of each one points straight down that
		//column. That is also why flipping X and Z above reverses the steering: it turns the
		//local Z around without touching Y.
		//
		//Rows are the node's X, Y and Z in the parent's space, which is the same layout the
		//identity version writes.
		void Basis(const float x[3], const float y[3], const float z[3],
			float px, float py, float pz)
		{
			const float values[16] =
			{
				x[0], x[1], x[2], 0.0f,
				y[0], y[1], y[2], 0.0f,
				z[0], z[1], z[2], 0.0f,
				px,   py,   pz,   1.0f
			};

			Raw(values, sizeof(values));
		}


		void RawBytes(const void* source, size_t size) { Raw(source, size); }

		const std::vector<unsigned char>& Data() const { return m_Data; }

	private:

		void Raw(const void* source, size_t size)
		{
			const unsigned char* bytes = (const unsigned char*)source;

			m_Data.insert(m_Data.end(), bytes, bytes + size);
		}

		std::vector<unsigned char> m_Data;
	};


	const int NODE_DUMMY = 1;
	const int NODE_MESH = 2;


	//One vertex: position, normal, texture coordinate and tangent - 44 bytes, which is the
	//stride the readers assume and which a real file matches exactly
	void Vertex(Buffer& out, float px, float py, float pz,
		float nx, float ny, float nz, float u, float v)
	{
		out.Float(px); out.Float(py); out.Float(pz);
		out.Float(nx); out.Float(ny); out.Float(nz);
		out.Float(u); out.Float(v);

		//Tangent. Any unit vector perpendicular to the normal will do for flat shading,
		//and picking one keeps the shader from dividing by zero.
		float tx = -ny, ty = nx, tz = 0.0f;

		if (tx == 0.0f && ty == 0.0f)
		{
			tx = 1.0f;
		}

		out.Float(tx); out.Float(ty); out.Float(tz);
	}


	//THE COLLISION SHELL: A LOW-POLY VERSION OF THE CAR, NOT A BOX.
	//
	//MEASURED OVER THE INSTALLED FLEET, 871 collider.kn5 files parsed to zero bytes remaining:
	//
	//    triangles   min 12   p10 56   MEDIAN 96   p90 176   max 843
	//    a plain box (12 triangles or fewer): 3 of 871, two of them our own test cars
	//
	//So a box is what almost nobody ships, and this exporter was shipping one. Stock colliders
	//are a car-shaped hull spanning the whole body - ks_mazda_mx5_cup is 100 triangles over 52
	//vertices, ks_porsche_911_gt3_r_2016 is 104 over 54, both a single mesh on shader "GL"
	//under a root dummy called "FBX: collider.fbx".
	//
	//EIGHT STATIONS OF FIVE HEIGHTS. Each ring is 2*5 = 10 points (up the right side, down the
	//left), so the sides are 7*10*2 = 140 triangles and the two caps 8 each: 156 over 80
	//vertices. Between the fleet median of 96 and its p90 of 176, and close to the stock vertex
	//counts. The two numbers are meant to be changed together.
	const int HULL_STATIONS = 8;
	const int HULL_LEVELS = 5;
	const int HULL_RADIALS = HULL_LEVELS * 2;


	//One station's outline, taken from the car's own surface.
	//
	//At each station the section is measured at a fixed ladder of HEIGHTS: how far the body
	//reaches left and right at each rung. The ring runs up the right side and back down the
	//left, so it closes without a diagonal across the middle.
	struct HullRing
	{
		float x[16];
		float y[16];
		float z;
	};


	//BODY AND FIXTURES, NOT THE BODY SHELL.
	//
	//A first version took only the BODY parts, on the reasoning that AddBodyMesh is the SDK's
	//shell without fixtures and so could not be dragged down by a mudflap. The user rejected
	//it, and is right: **a great many cars are shaped largely by their fixtures - widebody
	//panels, splitters, skirts, wings - and some have no body mesh at all and are made
	//entirely of them.** A hull that ignores fixtures is the wrong shape on the first kind of
	//car and does not exist on the second.
	//
	//`parts` is body plus fixtures. Wheels and suspension live in `wheels[]` and `susp[]`, so
	//they stay out of the collision shell without needing to be excluded here - which is what
	//we want: AC drives those nodes itself and a wheel is not part of the body's collision.
	//
	//THE MUDFLAP QUESTION IS NOT ANSWERED BY THIS, and pretending otherwise would be worse
	//than leaving it open. The floor a car RESTS on is a separate measurement from the shape
	//it collides with, and WriteCollidersIni takes that one from the body shell where a car
	//has one. See [[ac-collider-lowest-fixture]] in the project memory.
	bool BuildHullRings(const AuExpKn5::Model& model, std::vector<HullRing>& rings)
	{
		std::vector<const AuExpKn5::MeshPart*> shell;

		//MIRRORS ARE NOT PART OF THE COLLISION SHELL.
		//
		//Measured on the AVG MS5: EFT_MIRROR spans x -0.946..0.946 and the collider came out at
		//exactly 0.946 - the mirrors WERE its width. The next widest thing on the whole car is
		//EFT_INDICATOR at 0.830, so a pair of mirrors was making the car collide 23 cm wider
		//than it is.
		//
		//They are excluded by NAME because that is what a mirror is, not because of where it
		//happens to reach: a thin arm on a stalk that folds or snaps in life and that AC models
		//none of. This is the one fixture type worth naming here - everything else that sticks
		//out is bodywork of some kind.
		float bodyFloor = 0.0f;
		bool bodyFloorKnown = false;

		for (size_t i = 0; i < model.parts.size(); i++)
		{
			if (model.parts[i].vertices.empty())
			{
				continue;
			}

			if (model.parts[i].name.find("EFT_MIRROR") != std::string::npos)
			{
				continue;
			}

			shell.push_back(&model.parts[i]);

			//THE FLOOR PAN, while we are walking these anyway.
			if (model.parts[i].name.compare(0, 4, "BODY") != 0)
			{
				continue;
			}

			for (size_t v = 0; v < model.parts[i].vertices.size(); v++)
			{
				const float y = model.parts[i].vertices[v].py;

				if (!bodyFloorKnown || y < bodyFloor)
				{
					bodyFloor = y;
					bodyFloorKnown = true;
				}
			}
		}

		if (shell.empty())
		{
			return false;
		}

		float minZ = 1e30f, maxZ = -1e30f;
		size_t points = 0;

		for (size_t i = 0; i < shell.size(); i++)
		{
			for (size_t v = 0; v < shell[i]->vertices.size(); v++)
			{
				const float z = shell[i]->vertices[v].pz;

				if (z < minZ) minZ = z;
				if (z > maxZ) maxZ = z;
			}

			points += shell[i]->vertices.size();
		}

		//A shell too small to describe is not a shell. The caller falls back to the box.
		if (points < 64 || maxZ - minZ < 0.5f)
		{
			return false;
		}

		const float step = (maxZ - minZ) / (float)(HULL_STATIONS - 1);

		//SLABS OVERLAP, deliberately. A station sampling only its own exact plane can find
		//nothing where the body is sparse, and a ring with no points collapses to a spike.
		//Three quarters of a spacing either side always catches geometry, and costs only a
		//little smoothing along the length.
		const float halfBand = step * 0.75f;

		rings.clear();

		for (int s = 0; s < HULL_STATIONS; s++)
		{
			const float z = minZ + step * (float)s;

			//ONE PASS TO COLLECT THE SLICE, then all the work on that.
			std::vector<float> sx, sy;

			for (size_t i = 0; i < shell.size(); i++)
			{
				const std::vector<AuExpKn5::Vertex>& vs = shell[i]->vertices;

				for (size_t v = 0; v < vs.size(); v++)
				{
					if (fabsf(vs[v].pz - z) <= halfBand)
					{
						sx.push_back(vs[v].px);
						sy.push_back(vs[v].py);
					}
				}
			}

			if (sx.size() < 8)
			{
				return false;
			}

			float rawLo = sy[0], rawHi = sy[0];

			for (size_t i = 1; i < sy.size(); i++)
			{
				if (sy[i] < rawLo) rawLo = sy[i];
				if (sy[i] > rawHi) rawHi = sy[i];
			}

			//NOTHING HANGS BELOW THE FLOOR PAN.
			//
			//Mudflaps live in EFT_TRIM_MISC on the AVG MS5, and that type ALSO holds real trim -
			//it spans y 0.147 to 1.301 - so the type cannot be excluded the way mirrors can.
			//But it does not need to be: a car rests on its floor pan, and the shell has no
			//business below it. TRIM_MISC reached 0.147 against a floor pan at 0.187, and the
			//collider floor came out at 0.154.
			//
			//This raises the shell rather than lowering it, so it can only ever make a car
			//ground out LESS. A splitter mounted as a fixture below the floor pan loses a
			//little of its protection, which is the safe direction to be wrong in.
			if (bodyFloorKnown && rawLo < bodyFloor)
			{
				rawLo = bodyFloor;
			}

			if (rawHi - rawLo < 0.05f)
			{
				return false;
			}

			//AN AERIAL IS NOT THE TOP OF THE CAR.
			//
			//Measured on the AVG MS5: at one station the top rung came out
			//`right -0.734  left -0.754  width 0.020` - a two centimetre sliver, 74 cm
			//off-centre. That is the aerial, and because it was the highest thing in the slab
			//it defined the ladder's top rung, so the section's roof edge collapsed onto it and
			//the loft had to span from the real roof out to a wire. The user saw it as the
			//aerial "causing issues", which is exactly what it was.
			//
			//So the section's height is taken from where the body has SUBSTANCE. The slab is
			//binned by height, each bin's width measured, and the ladder spans only the bins
			//reaching a fifth of the widest. A roof is half the car's width or more and always
			//survives; an aerial at one percent never does. Nothing is thrown away below that -
			//the trimmed range still contains every wide part of the section.
			const int PROBE_BINS = 32;

			float binWide[PROBE_BINS];
			float binLo[PROBE_BINS];
			float binHi[PROBE_BINS];
			bool binAny[PROBE_BINS];

			for (int i = 0; i < PROBE_BINS; i++)
			{
				binWide[i] = 0.0f;
				binLo[i] = 0.0f;
				binHi[i] = 0.0f;
				binAny[i] = false;
			}

			const float binStep = (rawHi - rawLo) / (float)PROBE_BINS;

			for (size_t q = 0; q < sx.size(); q++)
			{
				int b = (binStep > 1e-6f) ? (int)((sy[q] - rawLo) / binStep) : 0;

				if (b < 0) b = 0;
				if (b >= PROBE_BINS) b = PROBE_BINS - 1;

				if (!binAny[b] || sx[q] > binHi[b]) binHi[b] = sx[q];
				if (!binAny[b] || sx[q] < binLo[b]) binLo[b] = sx[q];
				binAny[b] = true;
			}

			float widest = 0.0f;

			for (int i = 0; i < PROBE_BINS; i++)
			{
				if (binAny[i])
				{
					binWide[i] = binHi[i] - binLo[i];

					if (binWide[i] > widest)
					{
						widest = binWide[i];
					}
				}
			}

			const float substantial = widest * 0.2f;

			int firstBin = -1, lastBin = -1;

			for (int i = 0; i < PROBE_BINS; i++)
			{
				if (binAny[i] && binWide[i] >= substantial)
				{
					if (firstBin < 0) firstBin = i;
					lastBin = i;
				}
			}

			if (firstBin < 0)
			{
				return false;
			}

			float loY = rawLo + binStep * (float)firstBin;
			float hiY = rawLo + binStep * (float)(lastBin + 1);

			if (hiY - loY < 0.05f)
			{
				return false;
			}

			//THE SECTION IS MEASURED AT FIXED HEIGHTS, NOT AT FIXED ANGLES.
			//
			//TWO EARLIER VERSIONS GOT THIS WRONG and both are worth remembering, because the
			//failures look different and have the same cause - asking the wrong question of the
			//slice.
			//
			//  1. the furthest DISTANCE projected along each of eight directions, placed at
			//     that distance in that direction. The distance a point projects along a
			//     direction is not where the point IS, so every diagonal inflated: a section
			//     2.0 wide and 1.0 tall put its 45 degree ring point a quarter of a metre above
			//     its own roof. It came out a bloated blob.
			//
			//  2. the slice's convex hull, sampled by rays from its centroid at eight fixed
			//     ANGLES. Better, and still not a car: an angular sample cannot say "wide at
			//     the sills, narrow at the roof", because the ray that leaves through the roof
			//     and the ray that leaves through the sill are at unrelated angles that shift
			//     as the centroid moves. Consecutive stations sampled different features and
			//     the loft twisted between them.
			//
			//A CAR SECTION IS A SILHOUETTE, so it is measured the way one is drawn: at a fixed
			//ladder of HEIGHTS, take how far the body reaches left and right. That is exactly
			//"how wide is the car at sill height, at waist height, at roof height", it stays on
			//the same feature from station to station, and it needs no centroid at all.
			//
			//The ring runs up the right side and back down the left, which closes the polygon
			//without a diagonal across the middle.
			HullRing ring;
			ring.z = z;

			const float rung = (hiY - loY) / (float)(HULL_LEVELS - 1);

			//Half a rung either side, so the bands tile the section without gaps or overlap.
			const float bandY = rung * 0.5f;

			float rightX[HULL_LEVELS];
			float leftX[HULL_LEVELS];
			float levelY[HULL_LEVELS];

			for (int i = 0; i < HULL_LEVELS; i++)
			{
				const float h = loY + rung * (float)i;

				levelY[i] = h;
				rightX[i] = 0.0f;
				leftX[i] = 0.0f;

				bool any = false;

				for (size_t q = 0; q < sx.size(); q++)
				{
					if (fabsf(sy[q] - h) > bandY)
					{
						continue;
					}

					if (!any || sx[q] > rightX[i]) rightX[i] = sx[q];
					if (!any || sx[q] < leftX[i]) leftX[i] = sx[q];
					any = true;
				}

				//A BAND WITH NOTHING IN IT INHERITS THE ONE BELOW rather than collapsing to
				//zero width. A pinched waist is a real shape; a section that snaps to a point
				//and back out is a spike, and spikes are what the last two attempts produced.
				if (!any)
				{
					if (i > 0)
					{
						rightX[i] = rightX[i - 1];
						leftX[i] = leftX[i - 1];
					}
					else
					{
						rightX[i] = 0.01f;
						leftX[i] = -0.01f;
					}
				}

				//SYMMETRICAL ABOUT THE CENTRELINE, and each rung takes the WIDER side.
				//
				//Cars are built and mirrored about x = 0 all through this exporter, so a
				//section that comes out lopsided is reporting a one-sided FIXTURE, not a
				//one-sided car. The number plate did it on the AVG MS5 - one rung at
				//`right +0.802  left -0.783`, its centre a centimetre off - and the aerial did
				//a far worse version before the height trim above caught it.
				//
				//Taking the wider side rather than averaging keeps the shell OUTSIDE nothing:
				//it still contains every point the section had, and it cannot be pulled
				//off-centre by something bolted to one side.
				const float half = (rightX[i] > -leftX[i]) ? rightX[i] : -leftX[i];

				rightX[i] = half;
				leftX[i] = -half;

				//Never a zero-width rung, for the same reason as above.
				if (rightX[i] - leftX[i] < 0.02f)
				{
					rightX[i] = 0.01f;
					leftX[i] = -0.01f;
				}
			}

			//Up the right side, then down the left. Counter-clockwise in x-right, y-up.
			for (int i = 0; i < HULL_LEVELS; i++)
			{
				ring.x[i] = rightX[i];
				ring.y[i] = levelY[i];
			}

			for (int i = 0; i < HULL_LEVELS; i++)
			{
				ring.x[HULL_LEVELS + i] = leftX[HULL_LEVELS - 1 - i];
				ring.y[HULL_LEVELS + i] = levelY[HULL_LEVELS - 1 - i];
			}

			rings.push_back(ring);
		}

		return true;
	}


	//WINDING IS COMPUTED, NOT ASSUMED. Guessing it by hand put the placeholder box inside-out
	//once already, and a lofted hull has far more ways to be wrong than a box has. Each
	//triangle normal is compared with the direction that face should point, and the last two
	//corners are swapped when the two disagree.
	void HullTriangle(std::vector<unsigned short>& idx, const std::vector<float>& px,
		const std::vector<float>& py, const std::vector<float>& pz,
		int a, int b, int c, float outX, float outY, float outZ)
	{
		const float ux = px[b] - px[a], uy = py[b] - py[a], uz = pz[b] - pz[a];
		const float vx = px[c] - px[a], vy = py[c] - py[a], vz = pz[c] - pz[a];

		const float nx = uy * vz - uz * vy;
		const float ny = uz * vx - ux * vz;
		const float nz = ux * vy - uy * vx;

		idx.push_back((unsigned short)a);

		if (nx * outX + ny * outY + nz * outZ >= 0.0f)
		{
			idx.push_back((unsigned short)b);
			idx.push_back((unsigned short)c);
		}
		else
		{
			idx.push_back((unsigned short)c);
			idx.push_back((unsigned short)b);
		}
	}


	int WriteHullMesh(Buffer& out, const char* name, const std::vector<HullRing>& rings)
	{
		const int S = (int)rings.size();
		const int R = HULL_RADIALS;

		std::vector<float> px, py, pz, nx, ny;

		for (int s = 0; s < S; s++)
		{
			//OUTWARD IS AWAY FROM THE SECTION'S OWN CENTRE, computed per ring. It used to be
			//the angle a radial sample was taken at, which stopped meaning anything once the
			//sections were measured by height instead - and it is the reference the winding
			//test below leans on, so a stale one would silently invert faces.
			float cx = 0.0f, cy = 0.0f;

			for (int k = 0; k < R; k++)
			{
				cx += rings[s].x[k];
				cy += rings[s].y[k];
			}

			cx /= (float)R;
			cy /= (float)R;

			for (int k = 0; k < R; k++)
			{
				px.push_back(rings[s].x[k]);
				py.push_back(rings[s].y[k]);
				pz.push_back(rings[s].z);

				float ox = rings[s].x[k] - cx;
				float oy = rings[s].y[k] - cy;

				const float len = sqrtf(ox * ox + oy * oy);

				if (len > 1e-6f)
				{
					ox /= len;
					oy /= len;
				}
				else
				{
					ox = 1.0f;
					oy = 0.0f;
				}

				nx.push_back(ox);
				ny.push_back(oy);
			}
		}

		std::vector<unsigned short> idx;

		for (int s = 0; s + 1 < S; s++)
		{
			for (int k = 0; k < R; k++)
			{
				const int k2 = (k + 1) % R;

				const int a = s * R + k;
				const int b = (s + 1) * R + k;
				const int c = (s + 1) * R + k2;
				const int d = s * R + k2;

				HullTriangle(idx, px, py, pz, a, b, c, nx[a], ny[a], 0.0f);
				HullTriangle(idx, px, py, pz, a, c, d, nx[a], ny[a], 0.0f);
			}
		}

		const int last = (S - 1) * R;

		for (int k = 1; k + 1 < R; k++)
		{
			HullTriangle(idx, px, py, pz, 0, k, k + 1, 0.0f, 0.0f, -1.0f);
			HullTriangle(idx, px, py, pz, last, last + k, last + k + 1, 0.0f, 0.0f, 1.0f);
		}

		out.Int(NODE_MESH);
		out.String(name);
		out.Int(0);
		out.Byte(1);

		//1/1/0, like every mesh in every real file - see WriteBoxMesh.
		out.Byte(1);
		out.Byte(1);
		out.Byte(0);

		out.Int((int)px.size());

		for (size_t v = 0; v < px.size(); v++)
		{
			Vertex(out, px[v], py[v], pz[v], nx[v], ny[v], 0.0f, 0.0f, 0.0f);
		}

		out.Int((int)idx.size());

		for (size_t i = 0; i < idx.size(); i++)
		{
			out.Short(idx[i]);
		}

		out.Int(0);      //material 0

		//The 29 byte tail: layer, LOD in and out, a bounding sphere, and whether it draws -
		//the same shape WriteBoxMesh writes, and the same 0..0 LOD range, because lods.ini is
		//what actually decides.
		out.Int(0);
		out.Float(0.0f);
		out.Float(0.0f);

		float loX = px[0], hiX = px[0], loY = py[0], hiY = py[0], loZ = pz[0], hiZ = pz[0];

		for (size_t v = 1; v < px.size(); v++)
		{
			if (px[v] < loX) loX = px[v];
			if (px[v] > hiX) hiX = px[v];
			if (py[v] < loY) loY = py[v];
			if (py[v] > hiY) hiY = py[v];
			if (pz[v] < loZ) loZ = pz[v];
			if (pz[v] > hiZ) hiZ = pz[v];
		}

		const float bx = (loX + hiX) * 0.5f;
		const float by = (loY + hiY) * 0.5f;
		const float bz = (loZ + hiZ) * 0.5f;

		const float rx = hiX - bx, ry = hiY - by, rz = hiZ - bz;

		out.Float(bx);
		out.Float(by);
		out.Float(bz);
		out.Float(sqrtf(rx * rx + ry * ry + rz * rz));

		out.Byte(1);     //renderable

		return (int)idx.size() / 3;
	}


	void WriteBoxMesh(Buffer& out, const char* name, const AuExpKn5::Bounds& bounds)
	{
		const float x0 = bounds.minX, x1 = bounds.maxX;
		const float y0 = bounds.minY, y1 = bounds.maxY;
		const float z0 = bounds.minZ, z1 = bounds.maxZ;

		out.Int(NODE_MESH);
		out.String(name);
		out.Int(0);      //no children
		out.Byte(1);     //active

		//castShadows, isVisible, isTransparent. Every mesh in every real file carries
		//1/1/0; a first attempt guessed 0/0/0 and the car came out INVISIBLE - CSP
		//reported its body collider as size 0,0,0 and the game then crashed rendering it.
		out.Byte(1);
		out.Byte(1);
		out.Byte(0);

		//Six faces, each with its own four vertices so the normals stay flat
		out.Int(24);

		//+Y top, -Y bottom, +X left, -X right, +Z front, -Z rear
		Vertex(out, x0, y1, z0, 0, 1, 0, 0, 0); Vertex(out, x1, y1, z0, 0, 1, 0, 1, 0);
		Vertex(out, x1, y1, z1, 0, 1, 0, 1, 1); Vertex(out, x0, y1, z1, 0, 1, 0, 0, 1);

		Vertex(out, x0, y0, z1, 0, -1, 0, 0, 0); Vertex(out, x1, y0, z1, 0, -1, 0, 1, 0);
		Vertex(out, x1, y0, z0, 0, -1, 0, 1, 1); Vertex(out, x0, y0, z0, 0, -1, 0, 0, 1);

		Vertex(out, x1, y0, z0, 1, 0, 0, 0, 0); Vertex(out, x1, y0, z1, 1, 0, 0, 1, 0);
		Vertex(out, x1, y1, z1, 1, 0, 0, 1, 1); Vertex(out, x1, y1, z0, 1, 0, 0, 0, 1);

		Vertex(out, x0, y0, z1, -1, 0, 0, 0, 0); Vertex(out, x0, y0, z0, -1, 0, 0, 1, 0);
		Vertex(out, x0, y1, z0, -1, 0, 0, 1, 1); Vertex(out, x0, y1, z1, -1, 0, 0, 0, 1);

		Vertex(out, x0, y0, z1, 0, 0, 1, 0, 0); Vertex(out, x1, y0, z1, 0, 0, 1, 1, 0);
		Vertex(out, x1, y1, z1, 0, 0, 1, 1, 1); Vertex(out, x0, y1, z1, 0, 0, 1, 0, 1);

		Vertex(out, x1, y0, z0, 0, 0, -1, 0, 0); Vertex(out, x0, y0, z0, 0, 0, -1, 1, 0);
		Vertex(out, x0, y1, z0, 0, 0, -1, 1, 1); Vertex(out, x1, y1, z0, 0, 0, -1, 0, 1);

		out.Int(36);

		//Wound so each triangle turns anticlockwise seen from the direction its own normal
		//points. The first version had these the other way round, which put every face
		//inside-out - a box shaded as though lit from within.
		for (int face = 0; face < 6; face++)
		{
			const unsigned short base = (unsigned short)(face * 4);

			out.Short((short)(base + 0)); out.Short((short)(base + 2)); out.Short((short)(base + 1));
			out.Short((short)(base + 0)); out.Short((short)(base + 3)); out.Short((short)(base + 2));
		}

		out.Int(0);      //material 0

		//The 29 byte tail: layer, LOD in and out, a bounding sphere, and whether it draws.
		//A real car has 0..0 for the LOD range because lods.ini is what actually decides.
		out.Int(0);
		out.Float(0.0f);
		out.Float(0.0f);

		const float cx = (x0 + x1) * 0.5f;
		const float cy = (y0 + y1) * 0.5f;
		const float cz = (z0 + z1) * 0.5f;

		const float dx = x1 - cx, dy = y1 - cy, dz = z1 - cz;

		out.Float(cx);
		out.Float(cy);
		out.Float(cz);
		out.Float(sqrtf(dx * dx + dy * dy + dz * dz));

		out.Byte(1);     //renderable
	}


	//A wheel, as a prism around the X axis. AC reports "RADIUS FRONT, P:0.3075, G:0.000000"
	//when the wheel dummies are empty - the graphics radius is measured from actual wheel
	//geometry, and with nothing there it reads zero. Giving it a real cylinder makes the
	//two agree, and the car gains visible wheels into the bargain.
	//
	//Local to its dummy, so the centre is the origin and X runs across the car.
	//Deliberately NOT mirrored between the two sides of the car. An earlier version
	//flipped the X coordinates for the left wheels while leaving the index order alone,
	//and mirroring reverses handedness - so the left wheels came out inside-out while the
	//right ones looked fine. A cylinder about the X axis is symmetric anyway, so both
	//sides can share the same local geometry and the same winding.
	void WriteWheelMesh(Buffer& out, const char* name, float radius, float width)
	{
		const int SIDES = 16;
		const float halfWidth = width * 0.5f;

		out.Int(NODE_MESH);
		out.String(name);
		out.Int(0);
		out.Byte(1);

		out.Byte(1);
		out.Byte(1);
		out.Byte(0);

		//Two rings for the tread band, plus a centre vertex at each end so the sides are
		//solid discs rather than an open tube - an open cylinder is hard to read as a wheel
		out.Int(SIDES * 4 + 2);

		for (int i = 0; i < SIDES; i++)
		{
			const float angle = (float)i / (float)SIDES * 6.28318531f;
			const float cy = cosf(angle);
			const float sz = sinf(angle);

			const float ny = cy;
			const float nz = sz;

			const float u = (float)i / (float)SIDES;

			//Outer rim face then inner, so each quad spans the tread
			out.Float(halfWidth);
			out.Float(cy * radius); out.Float(sz * radius);
			out.Float(0.0f); out.Float(ny); out.Float(nz);
			out.Float(u); out.Float(0.0f);
			out.Float(1.0f); out.Float(0.0f); out.Float(0.0f);

			out.Float(-halfWidth);
			out.Float(cy * radius); out.Float(sz * radius);
			out.Float(0.0f); out.Float(ny); out.Float(nz);
			out.Float(u); out.Float(1.0f);
			out.Float(1.0f); out.Float(0.0f); out.Float(0.0f);
		}

		//The two end discs. Their own rim vertices, because a disc faces along the axle
		//while the tread faces outwards and one vertex cannot carry both normals.
		const float outerX = halfWidth;
		const float innerX = -halfWidth;

		for (int side = 0; side < 2; side++)
		{
			const float x = (side == 0) ? outerX : innerX;
			const float nx = (side == 0) ? 1.0f : -1.0f;

			for (int i = 0; i < SIDES; i++)
			{
				const float angle = (float)i / (float)SIDES * 6.28318531f;

				out.Float(x);
				out.Float(cosf(angle) * radius); out.Float(sinf(angle) * radius);
				out.Float(nx); out.Float(0.0f); out.Float(0.0f);
				out.Float(cosf(angle) * 0.5f + 0.5f); out.Float(sinf(angle) * 0.5f + 0.5f);
				out.Float(0.0f); out.Float(1.0f); out.Float(0.0f);
			}
		}

		//Centre of each disc
		for (int side = 0; side < 2; side++)
		{
			const float x = (side == 0) ? outerX : innerX;
			const float nx = (side == 0) ? 1.0f : -1.0f;

			out.Float(x); out.Float(0.0f); out.Float(0.0f);
			out.Float(nx); out.Float(0.0f); out.Float(0.0f);
			out.Float(0.5f); out.Float(0.5f);
			out.Float(0.0f); out.Float(1.0f); out.Float(0.0f);
		}

		out.Int(SIDES * 6 + SIDES * 6);

		for (int i = 0; i < SIDES; i++)
		{
			const unsigned short a = (unsigned short)(i * 2);
			const unsigned short b = (unsigned short)(i * 2 + 1);
			const unsigned short c = (unsigned short)(((i + 1) % SIDES) * 2);
			const unsigned short d = (unsigned short)(((i + 1) % SIDES) * 2 + 1);

			//Wound outwards. Removing the left/right mirroring settled which of the two
			//orders is correct: with the mirror in place the right wheels looked right and
			//the left ones were inside-out, and unmirroring onto the LEFT variant turned
			//all four inside-out - so the right-hand order is the one that faces outwards,
			//and this is it.
			out.Short((short)a); out.Short((short)b); out.Short((short)c);
			out.Short((short)b); out.Short((short)d); out.Short((short)c);
		}

		//Fans out from each centre. The two sides wind opposite ways so both face outward.
		const unsigned short discBase = (unsigned short)(SIDES * 2);
		const unsigned short centreBase = (unsigned short)(SIDES * 4);

		for (int side = 0; side < 2; side++)
		{
			const unsigned short ring = (unsigned short)(discBase + side * SIDES);
			const unsigned short centre = (unsigned short)(centreBase + side);

			for (int i = 0; i < SIDES; i++)
			{
				const unsigned short a = (unsigned short)(ring + i);
				const unsigned short b = (unsigned short)(ring + ((i + 1) % SIDES));

				if (side == 0)
				{
					out.Short((short)centre); out.Short((short)a); out.Short((short)b);
				}
				else
				{
					out.Short((short)centre); out.Short((short)b); out.Short((short)a);
				}
			}
		}

		out.Int(0);

		out.Int(0);
		out.Float(0.0f);
		out.Float(0.0f);
		out.Float(0.0f); out.Float(0.0f); out.Float(0.0f);
		out.Float(sqrtf(radius * radius + halfWidth * halfWidth));
		out.Byte(1);
	}


	//IS THIS MESH A SEALED SOLID? A closed object cannot show its back faces - there is no
	//inside of a sealed box to look at - so duplicating one is work nobody will ever see.
	//An open shell is the opposite case and genuinely needs the copy: Automation's body has
	//no floor, so from underneath a single-sided shell simply is not there.
	//
	//Closed or open is computable rather than a judgement: build every triangle edge and
	//look for one used by a single triangle. A sealed mesh has none.
	//
	//WELD BY POSITION FIRST. kn5 splits a vertex wherever a uv or a normal changes, so a
	//sealed cube can carry 24 vertices and every edge then looks like a boundary. Measured
	//by index, all 240 meshes of one car read as open - a unanimous answer that meant the
	//measurement was wrong, not the car. Welded at a tenth of a millimetre, 24 of those 240
	//correctly come out sealed. That tolerance is finer than any seam and coarser than the
	//float noise between two copies of the same corner.
	//
	//Worth 1 to 14 per cent of a car, and it costs nothing visually: this removes only
	//duplicates that were unreachable by any camera.
	bool IsSealedSolid(const AuExpKn5::MeshPart& part)
	{
		if (part.indices.size() < 3 || part.vertices.empty())
		{
			return false;
		}

		std::map<std::tuple<int, int, int>, int> weld;
		std::vector<int> remap(part.vertices.size(), 0);

		for (size_t i = 0; i < part.vertices.size(); i++)
		{
			const std::tuple<int, int, int> key(
				(int)lroundf(part.vertices[i].px * 10000.0f),
				(int)lroundf(part.vertices[i].py * 10000.0f),
				(int)lroundf(part.vertices[i].pz * 10000.0f));

			const std::map<std::tuple<int, int, int>, int>::iterator found = weld.find(key);

			if (found == weld.end())
			{
				const int at = (int)weld.size();
				weld[key] = at;
				remap[i] = at;
			}
			else
			{
				remap[i] = found->second;
			}
		}

		std::map<std::pair<int, int>, int> edges;

		for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
		{
			const int v[3] = { remap[part.indices[t]],
							   remap[part.indices[t + 1]],
							   remap[part.indices[t + 2]] };

			for (int e = 0; e < 3; e++)
			{
				const int a = v[e];
				const int b = v[(e + 1) % 3];

				//a degenerate edge says nothing either way
				if (a == b)
				{
					continue;
				}

				edges[std::make_pair(a < b ? a : b, a < b ? b : a)]++;
			}
		}

		if (edges.empty())
		{
			return false;
		}

		for (std::map<std::pair<int, int>, int>::const_iterator it = edges.begin();
			it != edges.end(); ++it)
		{
			if (it->second == 1)
			{
				return false;
			}
		}

		return true;
	}


	//The same chunk facing the other way, for a surface that has to be seen from both
	//sides. Winding reversed AND normals negated: reversing alone would draw the back face
	//but light it as though it still faced forward, so a pillar's inside would come out lit
	//from behind.
	AuExpKn5::MeshPart FlipPart(const AuExpKn5::MeshPart& part)
	{
		AuExpKn5::MeshPart back = part;

		back.name += "_BACK";

		//Sunk a millimetre INTO the shell, not left coplanar with it.
		//
		//Two surfaces at identical depth is z-fighting: the renderer picks between them per
		//pixel, and where the back copy wins it draws a face whose normal points away from
		//the light. That is what put dark mottling and contour-like streaks across smooth
		//panels - it looked like a lighting or normals bug and was really two copies of the
		//same triangle arguing over the depth buffer.
		//
		//A millimetre is far below anything visible on a car panel and far above the depth
		//buffer's resolution at these ranges, so the front face always wins from outside
		//while the back copy still shows from within the cabin.
		const float SINK = 0.001f;

		for (size_t v = 0; v < back.vertices.size(); v++)
		{
			const float nx = back.vertices[v].nx;
			const float ny = back.vertices[v].ny;
			const float nz = back.vertices[v].nz;

			const float len = sqrtf(nx * nx + ny * ny + nz * nz);
			const float scale = len > 1e-6f ? SINK / len : 0.0f;

			back.vertices[v].px -= nx * scale;
			back.vertices[v].py -= ny * scale;
			back.vertices[v].pz -= nz * scale;

			back.vertices[v].nx = -nx;
			back.vertices[v].ny = -ny;
			back.vertices[v].nz = -nz;
		}

		for (size_t t = 0; t + 2 < back.indices.size(); t += 3)
		{
			const unsigned short swap = back.indices[t + 1];
			back.indices[t + 1] = back.indices[t + 2];
			back.indices[t + 2] = swap;
		}

		return back;
	}


	//One chunk of real geometry. Same node layout as the box, but the vertices come from
	//Automation instead of being generated, and the indices are already 16 bit because
	//the capture step remapped each chunk onto its own vertex list.
	void WriteRealMesh(Buffer& out, const AuExpKn5::MeshPart& part, bool useSecondUV,
		float cropU0, float cropV0, float cropU1, float cropV1, bool castShadows = true)
	{
		out.Int(NODE_MESH);
		out.String(part.name.c_str());
		out.Int(0);
		out.Byte(1);

		out.Byte(castShadows ? 1 : 0);                   //castShadows
		out.Byte(1);                                     //isVisible
		out.Byte(part.transparent ? 1 : 0);              //isTransparent

		out.Int((int)part.vertices.size());

		float minX = 0, minY = 0, minZ = 0, maxX = 0, maxY = 0, maxZ = 0;

		for (size_t i = 0; i < part.vertices.size(); i++)
		{
			const AuExpKn5::Vertex& v = part.vertices[i];

			out.Float(v.px); out.Float(v.py); out.Float(v.pz);
			out.Float(v.nx); out.Float(v.ny); out.Float(v.nz);
			//One uv goes out. Which one depends on what this material's mask turned out
			//to be: the stamp map is indexed by Automation's second set, everything else
			//by the first. A stamp mask that was cropped to this material's own patch
			//needs its uvs rescaled onto the smaller texture to match.
			if (useSecondUV && !part.uvLocked)
			{
				const float spanU = (cropU1 - cropU0) > 1e-9f ? (cropU1 - cropU0) : 1.0f;
				const float spanV = (cropV1 - cropV0) > 1e-9f ? (cropV1 - cropV0) : 1.0f;

				out.Float((v.u1 - cropU0) / spanU);
				out.Float((v.v1 - cropV0) / spanV);
			}
			else
			{
				out.Float(v.u);
				out.Float(v.v);
			}
			out.Float(v.tx); out.Float(v.ty); out.Float(v.tz);

			if (i == 0)
			{
				minX = maxX = v.px; minY = maxY = v.py; minZ = maxZ = v.pz;
			}
			else
			{
				if (v.px < minX) minX = v.px;  if (v.px > maxX) maxX = v.px;
				if (v.py < minY) minY = v.py;  if (v.py > maxY) maxY = v.py;
				if (v.pz < minZ) minZ = v.pz;  if (v.pz > maxZ) maxZ = v.pz;
			}
		}

		out.Int((int)part.indices.size());

		for (size_t i = 0; i < part.indices.size(); i++)
		{
			out.Short((short)part.indices[i]);
		}

		out.Int(part.material);

		out.Int(0);
		out.Float(0.0f);
		out.Float(0.0f);

		const float cx = (minX + maxX) * 0.5f;
		const float cy = (minY + maxY) * 0.5f;
		const float cz = (minZ + maxZ) * 0.5f;

		const float dx = maxX - cx, dy = maxY - cy, dz = maxZ - cz;

		out.Float(cx);
		out.Float(cy);
		out.Float(cz);
		out.Float(sqrtf(dx * dx + dy * dy + dz * dz));

		out.Byte(1);
	}

	//THE AXIS A `~prop:` MARKER NAMES IS THE CAR'S, NOT THE FIXTURE'S.
	//
	//The marker format is BeamNG's, and a BeamNG prop hangs off three reference nodes that
	//Automation lays out along the VEHICLE's axes - `dmref` at the origin with `dmx`, `dmy` and
	//`dmz` 100 mm along each of them - so "rotate about Y" names the CAR's Y, never the gauge's.
	//
	//READING IT AS THE FIXTURE'S OWN AXIS PUT EVERY NEEDLE ON THE WRONG PLANE. A dial glued to a
	//dashboard has its own Y pointing roughly UP, so the needles swept round flat like a
	//lighthouse. Measured off the export that was reported wrong: all five turning nodes came out
	//with local Z +0.000 +1.000 +0.000, dead world up, while their needle meshes were at their
	//THINNEST along the car's forward axis - and a needle can only be thin along the one
	//direction it turns about.
	//
	//The two conventions, both MEASURED rather than read off documentation:
	//    Automation's BeamNG  front wheels at y -1.20 against rear at +1.20, and the hood camera
	//                         ahead of the dash camera, so FORWARD IS -Y; wheel centres at
	//                         z +0.65, so UP IS +Z
	//    ours                 HUB_LF at (+0.606, +0.277, +0.922), so x LEFT, y UP, z FORWARD
	//
	//Both are right-handed, and that pins the third column without a third measurement: the map
	//must have determinant +1, which leaves x -> x. Being a proper rotation is also what lets the
	//marker's sign stay where it is - a turn of +d about the marker's axis is a turn of +d about
	//the mapped one - so STEP keeps whatever sign the description gave it.
	void MarkerAxisToCar(int pick, float out[3])
	{
		static const float kMap[3][3] =
		{
			{ 1.0f, 0.0f,  0.0f },   //marker X -> the car's left
			{ 0.0f, 0.0f, -1.0f },   //marker Y -> the car's rear
			{ 0.0f, 1.0f,  0.0f },   //marker Z -> up
		};

		//Y rather than Z for a marker that names no axis: it is the one nearly every gauge and
		//every steering wheel uses, and the old Z default now means straight up.
		const int row = (pick >= 0 && pick <= 2) ? pick : 1;

		//AND LEFT ALONE. A global flip was tried here and was WRONG: it was inferred from three
		//things all looking backwards at once, but the three do not share a sign.
		//
		//THE SPEEDO SETTLES IT, because a gauge can be read as a number rather than a direction.
		//At a true 120 km/h with the flip in, the needle sat on the 240 mark. The dial runs 270
		//degrees clockwise from 0 at the lower left, so 1 deg/km/h puts 120 km/h at azimuth 345
		//and its mirror at azimuth 105 - which is exactly where 240 is printed. The rev counter
		//agreed independently: near a 9000 limiter it read 3000, the same mirror. Both are right
		//with the mapping untouched.
		//
		//The other two have signs of their own and carry AC's sense there instead - the spinner
		//in `extra_animations.ini`'s AXIS, the wheel next to STEER_SIGN - so a single flip here
		//could only ever fix some of them. The boost needle's "starts at the wrong end" was not
		//a direction fault at all: its ZERO was computed in the marker's units against a STEP in
		//AC's, which parked it 600 degrees out.
		for (int k = 0; k < 3; k++)
		{
			out[k] = kMap[row][k];
		}
	}

	//...AND THEN TILTED ONTO THE FIXTURE IT BELONGS TO, because a dashboard is not vertical and a
	//steering column is not horizontal. A needle turning about the car's exact forward axis on a
	//dash raked twenty degrees sweeps an ellipse and cuts through its own face.
	//
	//The fixture's three axes are carried on the part, so whichever of them is nearest the car
	//axis is that same rotation give or take the rake. THE GATE IS WHAT KEEPS IT HONEST: nearest
	//of six signed directions is always within 55 degrees, so a fixture whose basis is not what
	//we expect would otherwise be free to move the axis a long way. Past 45 degrees it is not a
	//tilt of the intended axis at all, and the car's own axis is used unchanged.
	void SnapAxisToFixture(const float basis[3][3], float axis[3])
	{
		float bestDot = 0.0f;
		float bestLength = 1.0f;
		int bestAxis = -1;

		for (int a = 0; a < 3; a++)
		{
			const float length = sqrtf(basis[a][0] * basis[a][0]
				+ basis[a][1] * basis[a][1] + basis[a][2] * basis[a][2]);

			if (length < 1e-6f)
			{
				continue;
			}

			const float dot = (axis[0] * basis[a][0] + axis[1] * basis[a][1]
				+ axis[2] * basis[a][2]) / length;

			if (fabsf(dot) > fabsf(bestDot))
			{
				bestDot = dot;
				bestLength = length;
				bestAxis = a;
			}
		}

		//cos 45 degrees
		if (bestAxis < 0 || fabsf(bestDot) < 0.7071f)
		{
			return;
		}

		const float sign = (bestDot < 0.0f) ? -1.0f : 1.0f;

		for (int k = 0; k < 3; k++)
		{
			axis[k] = sign * basis[bestAxis][k] / bestLength;
		}
	}


	//...OR, FOR AN INTERIOR FIXTURE, TURNED BY THE FIXTURE LIST'S OWN ROTATION.
	//
	//Reported on the R271: a boost gauge on the A-pillar, its dial turned toward the driver and
	//tilted. An interior fixture arrives with an identity matrix, so SnapAxisToFixture has nothing
	//to lean on and the needle turned about the car's straight fore-aft axis - 66 degrees off its
	//own face.
	//
	//THE ROTATION IS IN THE FIXTURE LIST, degrees in fields 5/6/7, and its convention was FITTED
	//rather than guessed - a first guess composed them in the wrong order and came out 21.9 degrees
	//off. Every needle on that car was measured for the direction its mesh is flattest along (a
	//needle and its cap lie in the dial, so that is the dial's normal - and on the four flat gauges
	//it matched the axis AC already turned them about to 0.0 degrees). Then every axis assignment,
	//sign and order was tried against all five, and ONE reading fits, worst case 0.9 degrees, with
	//the next best at 5.7:
	//
	//    field 5  about AC's X (lateral), as given       applied first
	//    field 6  about AC's Z (fore-aft), as given       second
	//    field 7  about AC's Y (vertical), NEGATED        last
	//
	//That is in AC's axes, not Automation's (lateral, forward, up) - it is the result of the fit.
	//
	//IT TILTS, IT NEVER REVERSES. The flat gauges read rotations like -180 / 43.8 / 0, a half turn,
	//and they already turn the right way about the unrotated axis - so the marker's sense is the
	//CAR's, as MarkerAxisToCar says, and the rotation is only allowed to lean the line. Whichever
	//way along it lies nearer the axis we started from is kept.
	//
	//AND FOR A NEEDLE, THE MESH HAS THE LAST WORD when it agrees. The fit rests on one tilted
	//gauge, so where the part is clearly flat (thinnest extent under 0.7 of the next) and its
	//measured normal is within 15 degrees of the fitted one, the measurement is used. A wing is
	//never measured this way: it is flat too, but it turns about its span, not its normal.
	//
	//Returns 0 for untouched, 1 for turned by the fixture rotation, 2 for settled by the mesh.
	int TiltAxisByFixtureRotation(const float rotationDegrees[3],
		const std::vector<const AuExpKn5::MeshPart*>& pieces, bool measureFlatness, float axis[3])
	{
		if (fabsf(rotationDegrees[0]) < 0.5f && fabsf(rotationDegrees[1]) < 0.5f
			&& fabsf(rotationDegrees[2]) < 0.5f)
		{
			return 0;
		}

		const float toRad = 3.14159265f / 180.0f;
		const float start[3] = { axis[0], axis[1], axis[2] };
		float v[3] = { axis[0], axis[1], axis[2] };

		//Field 5 about X
		{
			const float a = rotationDegrees[0] * toRad, c = cosf(a), s = sinf(a);
			const float y = v[1], z = v[2];
			v[1] = y * c - z * s;
			v[2] = y * s + z * c;
		}

		//Field 6 about Z
		{
			const float a = rotationDegrees[1] * toRad, c = cosf(a), s = sinf(a);
			const float x = v[0], y = v[1];
			v[0] = x * c - y * s;
			v[1] = x * s + y * c;
		}

		//Field 7 about Y, negated
		{
			const float a = -rotationDegrees[2] * toRad, c = cosf(a), s = sinf(a);
			const float x = v[0], z = v[2];
			v[0] = x * c + z * s;
			v[2] = -x * s + z * c;
		}

		if (v[0] * start[0] + v[1] * start[1] + v[2] * start[2] < 0.0f)
		{
			v[0] = -v[0]; v[1] = -v[1]; v[2] = -v[2];
		}

		int how = 1;

		if (measureFlatness)
		{
			//Covariance of every vertex of the part, about its centroid
			double mean[3] = { 0, 0, 0 };
			double cov[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
			size_t count = 0;

			for (size_t k = 0; k < pieces.size(); k++)
			{
				const std::vector<AuExpKn5::Vertex>& p = pieces[k]->vertices;

				for (size_t i = 0; i < p.size(); i++)
				{
					mean[0] += p[i].px; mean[1] += p[i].py; mean[2] += p[i].pz;
					count++;
				}
			}

			if (count >= 8)
			{
				for (int a = 0; a < 3; a++)
				{
					mean[a] /= (double)count;
				}

				for (size_t k = 0; k < pieces.size(); k++)
				{
					const std::vector<AuExpKn5::Vertex>& p = pieces[k]->vertices;

					for (size_t i = 0; i < p.size(); i++)
					{
						const double d[3] = { p[i].px - mean[0], p[i].py - mean[1], p[i].pz - mean[2] };

						for (int a = 0; a < 3; a++)
						{
							for (int b = 0; b < 3; b++)
							{
								cov[a][b] += d[a] * d[b];
							}
						}
					}
				}

				//The least-spread direction, by power iteration on (trace - cov), whose largest
				//eigenvector is cov's smallest. Started from the fitted axis, so it converges on
				//the right one of any near-tie.
				const double trace = cov[0][0] + cov[1][1] + cov[2][2];
				double n[3] = { v[0], v[1], v[2] };

				for (int it = 0; it < 64; it++)
				{
					double m[3];

					for (int a = 0; a < 3; a++)
					{
						m[a] = trace * n[a] - (cov[a][0] * n[0] + cov[a][1] * n[1] + cov[a][2] * n[2]);
					}

					const double len = sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);

					if (len < 1e-18)
					{
						break;
					}

					for (int a = 0; a < 3; a++)
					{
						n[a] = m[a] / len;
					}
				}

				//Extent along it against the extent across it, the part's own measure of flatness
				float lo = 1e9f, hi = -1e9f, acrossLo = 1e9f, acrossHi = -1e9f;

				//Any direction perpendicular to n, for the "next" extent - the smaller of two tries
				double u[3] = { -n[1], n[0], 0.0 };

				if (fabs(n[2]) > 0.9)
				{
					u[0] = 0.0; u[1] = -n[2]; u[2] = n[1];
				}

				double w[3] = { n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0] };
				float uLo = 1e9f, uHi = -1e9f;

				for (size_t k = 0; k < pieces.size(); k++)
				{
					const std::vector<AuExpKn5::Vertex>& p = pieces[k]->vertices;

					for (size_t i = 0; i < p.size(); i++)
					{
						const float t = (float)(p[i].px * n[0] + p[i].py * n[1] + p[i].pz * n[2]);
						const float s = (float)(p[i].px * u[0] + p[i].py * u[1] + p[i].pz * u[2]);
						const float r = (float)(p[i].px * w[0] + p[i].py * w[1] + p[i].pz * w[2]);

						if (t < lo) lo = t;
						if (t > hi) hi = t;
						if (s < uLo) uLo = s;
						if (s > uHi) uHi = s;
						if (r < acrossLo) acrossLo = r;
						if (r > acrossHi) acrossHi = r;
					}
				}

				const float thin = hi - lo;
				const float across = fminf(uHi - uLo, acrossHi - acrossLo);

				const double nl = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
				double dot = (n[0] * v[0] + n[1] * v[1] + n[2] * v[2]) / (nl > 1e-12 ? nl : 1.0);

				if (thin < across * 0.7f && fabs(dot) > cos(15.0 * 3.14159265 / 180.0))
				{
					const double sign = dot < 0.0 ? -1.0 : 1.0;

					v[0] = (float)(sign * n[0] / nl);
					v[1] = (float)(sign * n[1] / nl);
					v[2] = (float)(sign * n[2] / nl);
					how = 2;
				}
			}
		}

		axis[0] = v[0]; axis[1] = v[1]; axis[2] = v[2];
		return how;
	}


	//AN ORTHONORMAL FRAME WHOSE Z IS THE AXIS THE PART SHOULD TURN ABOUT.
	//
	//X and Y only have to be perpendicular to it and to each other - nothing looks at them, they
	//exist so the frame is a rotation rather than a shear. Built from whichever world axis is
	//least aligned with Z, so the cross product never collapses.
	void FrameAboutZ(const float axis[3], float outX[3], float outY[3], float outZ[3])
	{
		float length = sqrtf(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);

		if (length < 1e-6f)
		{
			length = 1.0f;
			outZ[0] = 0.0f; outZ[1] = 0.0f; outZ[2] = 1.0f;
		}
		else
		{
			for (int k = 0; k < 3; k++)
			{
				outZ[k] = axis[k] / length;
			}
		}

		float helper[3] = { 1.0f, 0.0f, 0.0f };

		if (fabsf(outZ[0]) > 0.9f)
		{
			helper[0] = 0.0f;
			helper[1] = 1.0f;
		}

		//X = helper x Z, then Y = Z x X, which leaves a right-handed set.
		outX[0] = helper[1] * outZ[2] - helper[2] * outZ[1];
		outX[1] = helper[2] * outZ[0] - helper[0] * outZ[2];
		outX[2] = helper[0] * outZ[1] - helper[1] * outZ[0];

		float xl = sqrtf(outX[0] * outX[0] + outX[1] * outX[1] + outX[2] * outX[2]);

		if (xl < 1e-6f)
		{
			xl = 1.0f;
		}

		for (int k = 0; k < 3; k++)
		{
			outX[k] /= xl;
		}

		outY[0] = outZ[1] * outX[2] - outZ[2] * outX[1];
		outY[1] = outZ[2] * outX[0] - outZ[0] * outX[2];
		outY[2] = outZ[0] * outX[1] - outZ[1] * outX[0];
	}


	//A HINGED PANEL'S AXIS IS ITS LONG EDGE, AND THE PANEL SAYS WHICH THAT IS.
	//
	//THE MARKER CANNOT, here, and two rounds of testing went on believing it could. The axis a
	//`~prop:` marker names is picked off the COLOURED ARROW in Automation's fixture editor, and
	//that gizmo is the FIXTURE's own frame - so BeamNG, which turns the part about the axis the
	//arrow points along, gets a door right from a marker that names the same arrow whatever the
	//fixture's orientation. This exporter maps that letter onto the CAR's axes instead, which
	//the gauges settled and which is exactly true only while a fixture is square to the car. A
	//dashboard is; a door on the side of a bus, yawed 90 degrees, is not. The bus's doors were
	//reported opening sideways with one letter and flat like a shelf with the other, because
	//both letters name horizontal axes of the CAR and neither names the hinge.
	//
	//SO MEASURE IT. A door is a flat rectangle hung on one of its edges, and it is always the
	//LONG one - a bus leaf 2.36 m tall by 0.90 m wide hinges on the 2.36, a tailgate wider than
	//it is tall hinges on its width. That holds whichever way the panel is turned and needs
	//nothing from the marker at all, which is what makes it agree with BeamNG by construction.
	//
	//The marker still decides WHICH WAY it swings, through the sign of its travel, and it is
	//still what says the part moves at all. Only the axis comes off the geometry.
	//
	//REFUSED RATHER THAN GUESSED on anything this does not describe: a part that is not flat is
	//not a panel, and a panel within 15% of square has no long edge to speak of. Both fall back
	//to the marker's own axis, which is the behaviour every other prop has.
	bool HingeAxisOfPanel(const std::vector<const AuExpKn5::MeshPart*>& pieces, float out[3],
		float extents[3], float normal[3])
	{
		double mean[3] = { 0.0, 0.0, 0.0 };
		double cov[3][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } };
		size_t count = 0;

		for (size_t k = 0; k < pieces.size(); k++)
		{
			const std::vector<AuExpKn5::Vertex>& p = pieces[k]->vertices;

			for (size_t i = 0; i < p.size(); i++)
			{
				mean[0] += p[i].px; mean[1] += p[i].py; mean[2] += p[i].pz;
				count++;
			}
		}

		if (count < 8)
		{
			return false;
		}

		for (int a = 0; a < 3; a++)
		{
			mean[a] /= (double)count;
		}

		for (size_t k = 0; k < pieces.size(); k++)
		{
			const std::vector<AuExpKn5::Vertex>& p = pieces[k]->vertices;

			for (size_t i = 0; i < p.size(); i++)
			{
				const double d[3] = { p[i].px - mean[0], p[i].py - mean[1], p[i].pz - mean[2] };

				for (int a = 0; a < 3; a++)
				{
					for (int b = 0; b < 3; b++)
					{
						cov[a][b] += d[a] * d[b];
					}
				}
			}
		}

		//THE PANEL'S OWN THREE DIRECTIONS, by Jacobi rotations on the covariance.
		//
		//The long edge alone can be had by power iteration, and the first version of this did
		//exactly that - then measured the other two extents along an ARBITRARY pair
		//perpendicular to it. Those are the panel's real width and thickness only while it
		//happens to lie square to them. A door turned 45 degrees measured 0.67 by 0.67 instead
		//of 0.91 by 0.04, read as "not flat", and was refused: a rectangle thrown out for the
		//crime of being mounted at an angle, which is the one thing this rule exists to be
		//immune to. All three directions come out of the same decomposition now.
		double v[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
		double a[3][3];

		for (int i = 0; i < 3; i++)
		{
			for (int j = 0; j < 3; j++)
			{
				a[i][j] = cov[i][j];
			}
		}

		for (int sweep = 0; sweep < 24; sweep++)
		{
			int p = 0, q = 1;
			double biggest = fabs(a[0][1]);

			if (fabs(a[0][2]) > biggest) { biggest = fabs(a[0][2]); p = 0; q = 2; }
			if (fabs(a[1][2]) > biggest) { biggest = fabs(a[1][2]); p = 1; q = 2; }

			if (biggest < 1e-14)
			{
				break;
			}

			const double theta = 0.5 * atan2(2.0 * a[p][q], a[q][q] - a[p][p]);
			const double c = cos(theta), s = sin(theta);

			for (int k = 0; k < 3; k++)
			{
				const double akp = a[k][p], akq = a[k][q];
				a[k][p] = c * akp - s * akq;
				a[k][q] = s * akp + c * akq;
			}

			for (int k = 0; k < 3; k++)
			{
				const double apk = a[p][k], aqk = a[q][k];
				a[p][k] = c * apk - s * aqk;
				a[q][k] = s * apk + c * aqk;

				const double vkp = v[k][p], vkq = v[k][q];
				v[k][p] = c * vkp - s * vkq;
				v[k][q] = s * vkp + c * vkq;
			}
		}

		//Sorted by spread: the long edge first, then across the panel, then its thickness.
		int order[3] = { 0, 1, 2 };

		for (int i = 0; i < 2; i++)
		{
			for (int j = i + 1; j < 3; j++)
			{
				if (a[order[j]][order[j]] > a[order[i]][order[i]])
				{
					const int swap = order[i]; order[i] = order[j]; order[j] = swap;
				}
			}
		}

		double best[3];

		for (int k = 0; k < 3; k++)
		{
			best[k] = v[k][order[0]];
		}

		//THE EXTENT ALONG EACH OF THE THREE, which is what the shape is judged on - and what
		//the report prints, so the judgement can be argued with.
		float lo[3] = { 1e9f, 1e9f, 1e9f };
		float hi[3] = { -1e9f, -1e9f, -1e9f };

		for (size_t k = 0; k < pieces.size(); k++)
		{
			const std::vector<AuExpKn5::Vertex>& p = pieces[k]->vertices;

			for (size_t i = 0; i < p.size(); i++)
			{
				for (int d = 0; d < 3; d++)
				{
					const float t = (float)(p[i].px * v[0][order[d]] + p[i].py * v[1][order[d]]
						+ p[i].pz * v[2][order[d]]);

					if (t < lo[d]) lo[d] = t;
					if (t > hi[d]) hi[d] = t;
				}
			}
		}

		extents[0] = hi[0] - lo[0];
		extents[1] = hi[1] - lo[1];
		extents[2] = hi[2] - lo[2];

		const float longEdge = extents[0];
		const float across = extents[1];
		const float thin = extents[2];

		//Flat, and longer than it is wide. A lever or a box is neither.
		if (thin > across * 0.25f || longEdge < across * 1.15f)
		{
			return false;
		}

		//POINTED UP WHEREVER IT CAN BE, so the marker's own sign keeps meaning one direction
		//across a car's whole set of doors rather than depending on which end of the edge the
		//measurement happened to converge on.
		if (best[1] < -0.01 || (fabs(best[1]) <= 0.01 && best[2] < 0.0))
		{
			best[0] = -best[0]; best[1] = -best[1]; best[2] = -best[2];
		}

		for (int a = 0; a < 3; a++)
		{
			out[a] = (float)best[a];

			//AND THE WAY THE PANEL FACES, the thinnest of the three - the direction a plug door
			//draws itself along as it swings. Same decomposition, so it costs nothing and adds
			//no second guess.
			normal[a] = (float)v[a][order[2]];
		}

		return true;
	}


	//AUTOMATION'S OWN PLACEMENT FOR A FIXTURE, in the coordinates the rest of this file uses.
	//
	//THE FIXTURE'S POSITION IS NOT THE MESH MATRIX'S TRANSLATION. The matrix carries the middle
	//of the TEMPLATE; fields 2, 3 and 4 of the fixture carry where it was actually put, and that
	//is the point Automation's own BeamNG exporter pivots a prop on. Using the matrix turned
	//every needle about the middle of its own blade - 14 mm out on the boost gauge, 15 on the
	//rev counter, 181 mm along the column on the steering wheel.
	//
	//Checked rather than assumed, by measuring the hub out of a finished model and comparing:
	//agreed to 0.4 mm on the rev counter and 0.2 mm on the boost gauge, two needles whose blades
	//lie at different angles so a coincidence would have shown up as a different error on each.
	//
	//A SHAPE HEURISTIC WAS TRIED FIRST and is gone. It picked whichever part of the fixture read
	//roundest across the dial, on the reasoning that the hub is the bit that does not move. It
	//worked, but only for an assembly that HAS a modelled hub, and nothing about a gauge
	//guarantees one - which is exactly the objection that sent me looking for this field.
	//
	//Centimetres to metres, and Automation's (lateral, forward, up) into ours (lateral, up,
	//forward). BODY's own offsets are added by the caller, the same as for any other pivot.
	//THE MOUNT, IN THE SPACE THE VERTICES ARE IN - the node's position and the point the
	//geometry is rebased against are the same value with BODY's offsets added by the caller.
	//
	//TWO CANDIDATES, AND WHICH IS RIGHT DEPENDS ON THE CAR:
	//
	//    the fixture list's own figure   the MOUNT, exact - the gauge car's hubs sit dead on it
	//    the matched mesh's placement    where the geometry ENDS UP, a few mm off the mount
	//
	//The fixture list holds its heights against a different datum from the mesh matrices, and
	//the gap is measured per car by the alignment. On the gauge car it is 15.6 cm against a body
	//lift of 15.1 - near enough that the fixture figure plus the lift lands on the hub to a
	//tenth of a millimetre. On the Rolypoly it is 73.2 cm against a body lift of ~0, and the
	//same sum put every pivot 0.73 m under its own geometry.
	//
	//SO THE GAP IS THE TEST. When it matches the body lift, the two lists are in the same frame
	//and the fixture list's mount is both available and exact. When it does not, the fixture
	//list's heights cannot be reconciled with the geometry at all, and the mesh's own placement
	//is the only point known to be where the part actually is - a few mm of template offset
	//being nothing beside being right about the metre.
	//
	//Both readings are measured, not assumed, and both cars were checked before this shipped.
	//
	//AND THE TEST WAS STILL WRONG, twice over, found on a bus whose gauges turned about a point
	//28 cm away from themselves.
	//
	//THE MESH BRANCH WAS IN THE WRONG SPACE. A placement is the raw matrix translation in
	//Automation's own centimetres - the same space and units as the fixture list, which is the
	//stated reason it is kept at all (see where m_MeshPlaces is filled). The caller adds BODY's
	//offsets to whichever candidate comes back, so subtracting them here moved the pivot down by
	//the body lift and forward by bodyShiftZ. That is exactly what two cars measure: the bus's
	//needles sat 28.2 cm off with a lift of 13.6 and a shift of 25.3 - sqrt of those two is 28.7
	//- and the 2000R's wheel sat 14.9 cm off with the same 13.6 lift and no shift.
	//
	//AND THE DATUM GAP CANNOT CHOOSE BETWEEN THEM. The test asked whether the gap between the two
	//lists matches the body lift, which held on the gauge car (15.6 against 15.1) and says
	//nothing anywhere else: the bus reads 1.6 against 13.6 and the 2000R 21.3 against 13.6, so
	//both fell to a branch built for the Rolypoly's 73 cm datum error.
	//
	//SO ASK THE PART. The pivot of a thing that turns has to lie on the thing - a needle's hub is
	//at one end of its blade, a wheel's is in the middle of its rim - and the writer is holding
	//the vertices. Both candidates are offered to the geometry and the nearer one wins, which
	//needs no datum, no per-car reasoning, and cannot be fooled by a list being measured from
	//somewhere unexpected: a candidate in the wrong frame is metres away and loses.
	bool PartsCentre(const std::vector<const AuExpKn5::MeshPart*>& pieces, float out[3])
	{
		float lo[3] = { 0.0f, 0.0f, 0.0f };
		float hi[3] = { 0.0f, 0.0f, 0.0f };
		bool any = false;

		for (size_t i = 0; i < pieces.size(); i++)
		{
			if (pieces[i] == NULL)
			{
				continue;
			}

			const std::vector<AuExpKn5::Vertex>& verts = pieces[i]->vertices;

			for (size_t v = 0; v < verts.size(); v++)
			{
				const float p[3] = { verts[v].px, verts[v].py, verts[v].pz };

				for (int k = 0; k < 3; k++)
				{
					if (!any || p[k] < lo[k])
					{
						lo[k] = p[k];
					}

					if (!any || p[k] > hi[k])
					{
						hi[k] = p[k];
					}
				}

				any = true;
			}
		}

		if (!any)
		{
			return false;
		}

		for (int k = 0; k < 3; k++)
		{
			out[k] = (lo[k] + hi[k]) * 0.5f;
		}

		return true;
	}


	float DistanceBetween(const float a[3], const float b[3])
	{
		const float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
		return sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
	}


	//`chosenIsMesh` and `missBy` are for the geometry report: which candidate won, and how far it
	//sits from the middle of the part. A needle's blade puts its own hub a centimetre or two out,
	//so the figure to worry about is a large one.
	void FixturePivotToBody(const AuExpKn5::Geometry& geometry, float bodyOffsetY,
		float px, float py, float pz, float mx, float my, float mz,
		const std::vector<const AuExpKn5::MeshPart*>& pieces, float out[3],
		int* chosenIsMesh = NULL, float* missBy = NULL)
	{
		//Automation's centimetres, and its axis order of (lateral, forward, up) against our
		//(lateral, up, forward). The mesh placement is already in our order and our metres.
		const float fromList[3] = { px * 0.01f, pz * 0.01f, py * 0.01f };
		const float fromMesh[3] = { mx, my, mz };

		const bool haveMesh = geometry.pivotIsMeshPlacement;
		float centre[3];

		//WHEN THE TWO SIT ON TOP OF EACH OTHER THERE IS NOTHING TO MEASURE. The fixture list is
		//the exact mount wherever it can be trusted - the gauge car's hubs land on it to a tenth
		//of a millimetre - and a placement is the middle of the template, a few mm away. So they
		//are only put to the geometry when they disagree by more than any template offset could
		//explain, which is the case where one of them is in the wrong frame entirely.
		const float LISTS_AGREE = 0.03f;

		if (haveMesh && DistanceBetween(fromList, fromMesh) > LISTS_AGREE
			&& PartsCentre(pieces, centre))
		{
			const float listMiss = DistanceBetween(fromList, centre);
			const float meshMiss = DistanceBetween(fromMesh, centre);
			const bool takeMesh = meshMiss < listMiss;

			for (int k = 0; k < 3; k++)
			{
				out[k] = takeMesh ? fromMesh[k] : fromList[k];
			}

			if (chosenIsMesh != NULL)
			{
				*chosenIsMesh = takeMesh ? 1 : 0;
			}

			if (missBy != NULL)
			{
				*missBy = takeMesh ? meshMiss : listMiss;
			}

			return;
		}

		//No geometry to ask - which cannot happen from either caller, since a pivot is only
		//wanted for a part that was found. The fixture list is the historical default.
		for (int k = 0; k < 3; k++)
		{
			out[k] = fromList[k];
		}

		if (chosenIsMesh != NULL)
		{
			*chosenIsMesh = -1;
		}
	}


	//Move a part out of body space and into a node's own frame: shift to the pivot, then express
	//it along the node's axes. Normals and tangents are directions, so they rotate but do not
	//shift - getting that wrong lights a part as though it faced somewhere else entirely.
	void RebaseIntoFrame(AuExpKn5::MeshPart& part, const float pivot[3],
		const float x[3], const float y[3], const float z[3])
	{
		for (size_t v = 0; v < part.vertices.size(); v++)
		{
			AuExpKn5::Vertex& vert = part.vertices[v];

			const float p[3] =
			{
				vert.px - pivot[0], vert.py - pivot[1], vert.pz - pivot[2]
			};

			vert.px = p[0] * x[0] + p[1] * x[1] + p[2] * x[2];
			vert.py = p[0] * y[0] + p[1] * y[1] + p[2] * y[2];
			vert.pz = p[0] * z[0] + p[1] * z[1] + p[2] * z[2];

			const float n[3] = { vert.nx, vert.ny, vert.nz };

			vert.nx = n[0] * x[0] + n[1] * x[1] + n[2] * x[2];
			vert.ny = n[0] * y[0] + n[1] * y[1] + n[2] * y[2];
			vert.nz = n[0] * z[0] + n[1] * z[1] + n[2] * z[2];

			const float t[3] = { vert.tx, vert.ty, vert.tz };

			vert.tx = t[0] * x[0] + t[1] * x[1] + t[2] * x[2];
			vert.ty = t[0] * y[0] + t[1] * y[1] + t[2] * y[2];
			vert.tz = t[0] * z[0] + t[1] * z[1] + t[2] * z[2];
		}
	}


	void WriteDummy(Buffer& out, const char* name, int childCount, float x, float y, float z,
		bool halfTurn = false)
	{
		out.Int(NODE_DUMMY);
		out.String(name);
		out.Int(childCount);
		out.Byte(1);
		out.Matrix(x, y, z, halfTurn);
	}


	//A node AC will TURN, oriented so its local Z is the axis the part should turn about.
	void WriteTurningDummy(Buffer& out, const char* name, int childCount,
		const float x[3], const float y[3], const float z[3],
		float px, float py, float pz)
	{
		out.Int(NODE_DUMMY);
		out.String(name);
		out.Int(childCount);
		out.Byte(1);
		out.Basis(x, y, z, px, py, pz);
	}


	//A tiny solid-colour PNG, built in memory. ksPerPixel samples txDiffuse and no real
	//car ships a material without one, so leaving the slot empty is not worth the risk -
	//and it gives the placeholder the car's own paint colour instead of flat grey.
	//Expands one 4x4 alpha block into 16 bytes.
	//
	//This is the BC3/BC4 alpha encoding: two endpoints followed by sixteen 3-bit indices
	//packed into six bytes. Whether the palette between the endpoints has six entries or
	//four plus explicit 0 and 255 depends on which endpoint is larger, which is the whole
	//trick of the format - it lets a block hold hard 0 and 255 alongside a gradient, and a
	//cutout mask is mostly exactly that.
	void DecodeAlphaBlock(const unsigned char* block, unsigned char out[16])
	{
		const unsigned char a0 = block[0];
		const unsigned char a1 = block[1];

		unsigned char palette[8];

		palette[0] = a0;
		palette[1] = a1;

		if (a0 > a1)
		{
			for (int k = 2; k < 8; k++)
			{
				palette[k] = (unsigned char)(((8 - k) * a0 + (k - 1) * a1) / 7);
			}
		}
		else
		{
			for (int k = 2; k < 6; k++)
			{
				palette[k] = (unsigned char)(((6 - k) * a0 + (k - 1) * a1) / 5);
			}

			palette[6] = 0;
			palette[7] = 255;
		}

		unsigned long long bits = 0;

		for (int i = 0; i < 6; i++)
		{
			bits |= (unsigned long long)block[2 + i] << (8 * i);
		}

		for (int i = 0; i < 16; i++)
		{
			out[i] = palette[(bits >> (3 * i)) & 7];
		}
	}


	//BC2's alpha is simpler: sixteen 4-bit values straight through, no endpoints
	void DecodeExplicitAlphaBlock(const unsigned char* block, unsigned char out[16])
	{
		for (int i = 0; i < 16; i++)
		{
			const unsigned char nibble = (block[i / 2] >> ((i % 2) * 4)) & 0x0F;

			out[i] = (unsigned char)(nibble * 17);
		}
	}


	//Pulls the alpha out of a block-compressed texture. Automation's opacity maps arrive
	//this way - all seven on the Bweb were DXT5 - so without this there are no cutouts at
	//all, which is exactly what the first attempt produced.
	bool ReadCompressedAlpha(const AuCarExpTexture* texture, std::vector<unsigned char>& outMask,
		unsigned int width, unsigned int height)
	{
		const AuCarExpPixelFormat format = texture->GetFormat();

		//BC1 carries at most one bit of alpha and no separate block, so it is not a mask.
		//BC5 is two-channel normal data. Neither is used for opacity.
		const bool interpolated =
			format == AuCarExpPixelFormat_DXT4 || format == AuCarExpPixelFormat_DXT5 ||
			format == AuCarExpPixelFormat_BC4;

		const bool explicitAlpha =
			format == AuCarExpPixelFormat_DXT2 || format == AuCarExpPixelFormat_DXT3;

		if (!interpolated && !explicitAlpha)
		{
			return false;
		}

		//BC4 is alpha-only at 8 bytes a block; the DXT2-5 family puts the colour block
		//after the alpha one, making 16
		const unsigned int blockBytes = (format == AuCarExpPixelFormat_BC4) ? 8 : 16;

		const unsigned int blocksX = (width + 3) / 4;
		const unsigned int blocksY = (height + 3) / 4;

		if ((size_t)blocksX * blocksY * blockBytes > texture->GetBufferSize())
		{
			return false;
		}

		const unsigned char* base = (const unsigned char*)texture->GetPixelBuffer();

		outMask.assign((size_t)width * height, 255);

		for (unsigned int by = 0; by < blocksY; by++)
		{
			for (unsigned int bx = 0; bx < blocksX; bx++)
			{
				const unsigned char* block = base + ((size_t)by * blocksX + bx) * blockBytes;

				unsigned char texels[16];

				if (explicitAlpha)
				{
					DecodeExplicitAlphaBlock(block, texels);
				}
				else
				{
					DecodeAlphaBlock(block, texels);
				}

				for (int i = 0; i < 16; i++)
				{
					const unsigned int x = bx * 4 + (i % 4);
					const unsigned int y = by * 4 + (i / 4);

					//The last block in a row or column can hang over the edge
					if (x < width && y < height)
					{
						outMask[(size_t)y * width + x] = texels[i];
					}
				}
			}
		}

		return true;
	}


	//Expands one 4x4 BC1 colour block into 16 RGB triples.
	//
	//Two RGB565 endpoints and sixteen 2-bit indices. As with the alpha block, the palette
	//depends on which endpoint compares larger: the greater case interpolates two thirds,
	//the lesser gives one midpoint and a transparent slot. BC2 and BC3 always use the
	//greater case because they carry their alpha separately.
	void DecodeColourBlock(const unsigned char* block, bool opaqueMode, unsigned char out[16][3])
	{
		const unsigned short c0 = (unsigned short)(block[0] | (block[1] << 8));
		const unsigned short c1 = (unsigned short)(block[2] | (block[3] << 8));

		unsigned char palette[4][3];

		//565 to 888, replicating the high bits into the low ones so white stays white
		const unsigned short colours[2] = { c0, c1 };

		for (int i = 0; i < 2; i++)
		{
			const unsigned short c = colours[i];

			const unsigned char r5 = (unsigned char)((c >> 11) & 0x1F);
			const unsigned char g6 = (unsigned char)((c >> 5) & 0x3F);
			const unsigned char b5 = (unsigned char)(c & 0x1F);

			palette[i][0] = (unsigned char)((r5 << 3) | (r5 >> 2));
			palette[i][1] = (unsigned char)((g6 << 2) | (g6 >> 4));
			palette[i][2] = (unsigned char)((b5 << 3) | (b5 >> 2));
		}

		if (c0 > c1 || opaqueMode)
		{
			for (int k = 0; k < 3; k++)
			{
				palette[2][k] = (unsigned char)((2 * palette[0][k] + palette[1][k]) / 3);
				palette[3][k] = (unsigned char)((palette[0][k] + 2 * palette[1][k]) / 3);
			}
		}
		else
		{
			for (int k = 0; k < 3; k++)
			{
				palette[2][k] = (unsigned char)((palette[0][k] + palette[1][k]) / 2);
				palette[3][k] = 0;
			}
		}

		for (int i = 0; i < 16; i++)
		{
			const unsigned char index = (block[4 + i / 4] >> ((i % 4) * 2)) & 3;

			out[i][0] = palette[index][0];
			out[i][1] = palette[index][1];
			out[i][2] = palette[index][2];
		}
	}


	//TEXTURES WHOSE BYTES ARE BLUE-GREEN-RED WHATEVER THEIR FORMAT SAYS.
	//
	//RenderedLiveryMaterial arrives as a 4096 square render labelled A8B8G8R8, with a normal and
	//roughness/metal maps labelled the same. Despite the name it is NOT a livery editor -
	//Automation has none; per the user it is a very old fixture whose format nothing else uses
	//any more. "Livery" below means only that material. Read
	//as that label says - red first - a player's jeep came out with its blue and cyan stripes
	//yellow and red, and the door blotchy, because the normal map's sideways and outward
	//components traded places too (reported 2026-12-01). The bytes are in the same B,G,R,A
	//order as every A8R8G8B8 texture, whose decoding is confirmed by the reds of a custom-image
	//badge coming out red.
	//
	//Scoped to the livery's own textures rather than to the format, because the STAMP map is
	//also labelled A8B8G8R8 and its channels have been confirmed cutting correctly in game as
	//read - so the label is right for that texture and wrong for the livery's. Filled by
	//WriteCarModel before anything is decoded.
	std::set<const AuCarExpTexture*> g_BgraTextures;


	//Decodes any texture Automation hands over into straight RGBA. Returns false for a
	//format that is not handled, which leaves the material on its flat tint rather than
	//painting it with nonsense.
	bool DecodeTexture(const AuCarExpTexture* texture, std::vector<unsigned char>& outRGBA,
		unsigned int& outWidth, unsigned int& outHeight)
	{
		if (!texture || !texture->GetPixelBuffer())
		{
			return false;
		}

		const AuCarExpPixelFormat format = texture->GetFormat();

		outWidth = texture->GetWidth();
		outHeight = texture->GetHeight();

		if (outWidth == 0 || outHeight == 0)
		{
			return false;
		}

		outRGBA.assign((size_t)outWidth * outHeight * 4, 255);

		const unsigned char* base = (const unsigned char*)texture->GetPixelBuffer();

		const bool packed =
			format == AuCarExpPixelFormat_A8R8G8B8 || format == AuCarExpPixelFormat_X8R8G8B8 ||
			format == AuCarExpPixelFormat_A8B8G8R8 || format == AuCarExpPixelFormat_X8B8G8R8;

		if (packed)
		{
			const bool swapped =
				(format == AuCarExpPixelFormat_A8B8G8R8 || format == AuCarExpPixelFormat_X8B8G8R8)
				&& g_BgraTextures.find(texture) == g_BgraTextures.end();

			const bool hasAlpha =
				format == AuCarExpPixelFormat_A8R8G8B8 || format == AuCarExpPixelFormat_A8B8G8R8;

			const int pitch = texture->GetPitch();

			//The pitch is taken on trust otherwise, and walking rows with a wrong one reads
			//straight off the end of the buffer
			if (pitch < (int)(outWidth * 4)
				|| (size_t)pitch * outHeight > texture->GetBufferSize())
			{
				return false;
			}

			for (unsigned int y = 0; y < outHeight; y++)
			{
				const unsigned char* row = base + (size_t)y * pitch;

				for (unsigned int x = 0; x < outWidth; x++)
				{
					const unsigned char* p = row + (size_t)x * 4;
					unsigned char* q = &outRGBA[((size_t)y * outWidth + x) * 4];

					//Stored BGRA unless the format says the red and blue are the other way
					q[0] = swapped ? p[0] : p[2];
					q[1] = p[1];
					q[2] = swapped ? p[2] : p[0];
					q[3] = hasAlpha ? p[3] : 255;
				}
			}

			return true;
		}

		if (format == AuCarExpPixelFormat_GreyScale)
		{
			const int pitch = texture->GetPitch();

			if (pitch < (int)outWidth || (size_t)pitch * outHeight > texture->GetBufferSize())
			{
				return false;
			}

			for (unsigned int y = 0; y < outHeight; y++)
			{
				const unsigned char* row = base + (size_t)y * pitch;

				for (unsigned int x = 0; x < outWidth; x++)
				{
					unsigned char* q = &outRGBA[((size_t)y * outWidth + x) * 4];

					q[0] = q[1] = q[2] = row[x];
					q[3] = 255;
				}
			}

			return true;
		}

		//Block compressed. BC1 is colour only at 8 bytes a block; the rest put an 8 byte
		//alpha block in front of the colour one.
		const bool bc1 = format == AuCarExpPixelFormat_DXT1;

		const bool explicitAlpha =
			format == AuCarExpPixelFormat_DXT2 || format == AuCarExpPixelFormat_DXT3;

		const bool interpolatedAlpha =
			format == AuCarExpPixelFormat_DXT4 || format == AuCarExpPixelFormat_DXT5;

		//BC4 is one channel, 8 bytes a block, encoded exactly like BC3's alpha half - so
		//the alpha decoder already handles it and the value is written to r, g and b.
		//Automation keeps carbon fibre's weave in a BC4 map, which is why every carbon
		//panel stayed flat: the map was there and simply could not be read.
		const bool bc4 = format == AuCarExpPixelFormat_BC4;

		//BC5 is two BC4 blocks back to back - X in the first, Y in the second - and it is
		//what normal maps arrive in. Not decoding it meant every normal map Automation
		//offered was silently dropped: the wheels had no surface relief and the tyres came
		//out as flat slicks, because the tread lives entirely in the normal map.
		const bool bc5 = format == AuCarExpPixelFormat_BC5;

		if (!bc1 && !explicitAlpha && !interpolatedAlpha && !bc4 && !bc5)
		{
			return false;
		}

		const unsigned int blockBytes = (bc1 || bc4) ? 8 : 16;

		const unsigned int blocksX = (outWidth + 3) / 4;
		const unsigned int blocksY = (outHeight + 3) / 4;

		if ((size_t)blocksX * blocksY * blockBytes > texture->GetBufferSize())
		{
			return false;
		}

		for (unsigned int by = 0; by < blocksY; by++)
		{
			for (unsigned int bx = 0; bx < blocksX; bx++)
			{
				const unsigned char* block = base + ((size_t)by * blocksX + bx) * blockBytes;

				unsigned char alpha[16];

				if (explicitAlpha)       DecodeExplicitAlphaBlock(block, alpha);
				else if (interpolatedAlpha) DecodeAlphaBlock(block, alpha);
				else                     memset(alpha, 255, sizeof(alpha));

				unsigned char colour[16][3];

				if (bc4)
				{
					//One channel across all three: a BC4 map is a grain, not a colour
					unsigned char grey[16];
					DecodeAlphaBlock(block, grey);

					for (int i = 0; i < 16; i++)
					{
						colour[i][0] = grey[i];
						colour[i][1] = grey[i];
						colour[i][2] = grey[i];
						alpha[i] = 255;
					}
				}
				else if (bc5)
				{
					//X and Y are stored; Z is whatever is left of a unit vector. AC wants a
					//three channel tangent-space map, so it has to be rebuilt here.
					unsigned char nx[16], ny[16];

					DecodeAlphaBlock(block, nx);
					DecodeAlphaBlock(block + 8, ny);

					for (int i = 0; i < 16; i++)
					{
						const float x = (float)nx[i] / 127.5f - 1.0f;
						const float y = (float)ny[i] / 127.5f - 1.0f;

						float zz = 1.0f - x * x - y * y;

						if (zz < 0.0f)
						{
							zz = 0.0f;
						}

						const float z = sqrtf(zz);

						colour[i][0] = nx[i];
						colour[i][1] = ny[i];
						colour[i][2] = (unsigned char)((z + 1.0f) * 127.5f);
						alpha[i] = 255;
					}
				}
				else
				{
					//BC2 and BC3 always take the four-colour palette; only BC1 has the
					//one-bit-alpha variant
					DecodeColourBlock(bc1 ? block : block + 8, !bc1, colour);
				}

				for (int i = 0; i < 16; i++)
				{
					const unsigned int x = bx * 4 + (i % 4);
					const unsigned int y = by * 4 + (i / 4);

					if (x >= outWidth || y >= outHeight)
					{
						continue;
					}

					unsigned char* q = &outRGBA[((size_t)y * outWidth + x) * 4];

					q[0] = colour[i][0];
					q[1] = colour[i][1];
					q[2] = colour[i][2];
					q[3] = alpha[i];
				}
			}
		}

		return true;
	}


	//Pulls one channel out of an Automation texture and returns it as an 8-bit alpha mask.
	//Only the uncompressed formats are handled; a block-compressed opacity map would need
	//decoding, and returning false there simply leaves the material solid rather than
	//risking a hole in the wrong place.
	bool ReadOpacityMask(const AuCarExpTexture* texture, AuCarExpPixelChannel channel,
		float multiplier, std::vector<unsigned char>& outMask,
		unsigned int& outWidth, unsigned int& outHeight)
	{
		if (!texture || !texture->GetPixelBuffer())
		{
			return false;
		}

		const AuCarExpPixelFormat format = texture->GetFormat();

		const bool packed =
			format == AuCarExpPixelFormat_A8R8G8B8 || format == AuCarExpPixelFormat_X8R8G8B8 ||
			format == AuCarExpPixelFormat_A8B8G8R8 || format == AuCarExpPixelFormat_X8B8G8R8;

		const bool grey = format == AuCarExpPixelFormat_GreyScale;

		outWidth = texture->GetWidth();
		outHeight = texture->GetHeight();

		if (outWidth == 0 || outHeight == 0)
		{
			return false;
		}

		//Block-compressed maps go through the decoder. Only their alpha is recoverable
		//without unpacking the colour blocks as well, which is all an opacity map needs -
		//every one Automation produced used the alpha channel.
		if (!packed && !grey)
		{
			//A CUSTOM MATERIAL MAY KEEP ITS OPACITY IN A COLOUR CHANNEL.
			//
			//This used to give up here, on the reasoning that only the alpha of a compressed map
			//is recoverable without unpacking the colour blocks too - and that every opacity map
			//Automation itself produces uses alpha, which is true.
			//
			//A workshop material need not. One grille mod keeps its cutout in the GREEN channel of
			//a block-compressed map, so the mask was never read, maskSource stayed "none", the
			//material missed the cutout test and went out on ksPerPixelNM instead of ksPerPixelAT_NM.
			//A see-through grille arrived in AC as a solid panel.
			//
			//The colour blocks CAN be unpacked - DecodeTexture already does it for the diffuse maps
			//and handles the whole DXT family - so there is no reason left to refuse.
			if (channel != AuCarExpPixelChannel_A)
			{
				std::vector<unsigned char> rgba;

				if (!DecodeTexture(texture, rgba, outWidth, outHeight))
				{
					return false;
				}

				//DecodeTexture hands back R,G,B,A per pixel; the enum is A,R,G,B
				const int lane = channel == AuCarExpPixelChannel_R ? 0
					: channel == AuCarExpPixelChannel_G ? 1
					: channel == AuCarExpPixelChannel_B ? 2 : 3;

				outMask.resize((size_t)outWidth * (size_t)outHeight);

				if (rgba.size() < outMask.size() * 4)
				{
					return false;
				}

				for (size_t i = 0; i < outMask.size(); i++)
				{
					float v = (float)rgba[i * 4 + lane] * multiplier;

					if (v < 0.0f) v = 0.0f;
					if (v > 255.0f) v = 255.0f;

					outMask[i] = (unsigned char)v;
				}

				return true;
			}

			if (!ReadCompressedAlpha(texture, outMask, outWidth, outHeight))
			{
				return false;
			}

			if (multiplier != 1.0f)
			{
				for (size_t i = 0; i < outMask.size(); i++)
				{
					float scaled = (float)outMask[i] * multiplier;

					if (scaled < 0.0f) scaled = 0.0f;
					if (scaled > 255.0f) scaled = 255.0f;

					outMask[i] = (unsigned char)scaled;
				}
			}

			return true;
		}

		const unsigned char* base = (const unsigned char*)texture->GetPixelBuffer();
		const int pitch = texture->GetPitch();

		//Same guard as the decoder: a pitch that does not match the buffer would walk off
		//the end of it, which is how the DDS work first crashed Automation mid-export
		const unsigned int bytesPerPixel = grey ? 1u : 4u;

		if (pitch < (int)(outWidth * bytesPerPixel)
			|| (size_t)pitch * outHeight > texture->GetBufferSize())
		{
			return false;
		}

		outMask.assign((size_t)outWidth * outHeight, 255);

		//Which byte of the pixel holds the channel we were asked for. The A8B8G8R8 family
		//swaps red and blue round; alpha stays put in both. Not for the livery's textures,
		//which are blue-green-red whatever they are labelled - see g_BgraTextures.
		const bool swapped =
			(format == AuCarExpPixelFormat_A8B8G8R8 || format == AuCarExpPixelFormat_X8B8G8R8)
			&& g_BgraTextures.find(texture) == g_BgraTextures.end();

		int byteIndex = 3;

		if (channel == AuCarExpPixelChannel_R) byteIndex = swapped ? 0 : 2;
		else if (channel == AuCarExpPixelChannel_G) byteIndex = 1;
		else if (channel == AuCarExpPixelChannel_B) byteIndex = swapped ? 2 : 0;

		for (unsigned int y = 0; y < outHeight; y++)
		{
			const unsigned char* row = base + (size_t)y * pitch;

			for (unsigned int x = 0; x < outWidth; x++)
			{
				const unsigned char value = grey ? row[x] : row[(size_t)x * 4 + byteIndex];

				float scaled = (float)value * multiplier;

				if (scaled < 0.0f) scaled = 0.0f;
				if (scaled > 255.0f) scaled = 255.0f;

				outMask[(size_t)y * outWidth + x] = (unsigned char)scaled;
			}
		}

		return true;
	}


	//Does any chunk using this material actually carry a second UV set?
	//
	//The stamp map is addressed by UV1, and a mesh that was never mapped into it arrives
	//with UV1 flat - every vertex the same, usually zero. Sampling a car-wide cutout mask
	//at one fixed point discards the whole chunk or none of it, at random, which is what
	//removed the inside of the headlights and parts of the steering wheel. Interior parts
	//are not stamped onto the body, so they have nothing meaningful there.
	bool StampUVBounds(const AuExpKn5::Model& model, size_t material,
		float& outMinU, float& outMaxU, float& outMinV, float& outMaxV)
	{
		bool any = false;

		for (size_t p = 0; p < model.parts.size(); p++)
		{
			if (model.parts[p].material != (int)material || model.parts[p].vertices.empty())
			{
				continue;
			}

			const std::vector<AuExpKn5::Vertex>& verts = model.parts[p].vertices;

			for (size_t v = 0; v < verts.size(); v++)
			{
				if (!any)
				{
					outMinU = outMaxU = verts[v].u1;
					outMinV = outMaxV = verts[v].v1;
					any = true;
				}
				else
				{
					if (verts[v].u1 < outMinU) outMinU = verts[v].u1;
					if (verts[v].u1 > outMaxU) outMaxU = verts[v].u1;
					if (verts[v].v1 < outMinV) outMinV = verts[v].v1;
					if (verts[v].v1 > outMaxV) outMaxV = verts[v].v1;
				}
			}
		}

		//A real mapping spans some area; a missing one is a single point
		return any && ((outMaxU - outMinU) > 1e-5f || (outMaxV - outMinV) > 1e-5f);
	}


	//The smallest power of two that covers n, never going past a limit that is itself a
	//power of two - the texture's own size, so a crop can always fall back to the whole thing.
	int NextPow2AtMost(int n, int limit)
	{
		int p = 4;

		while (p < n && p < limit)
		{
			p *= 2;
		}

		return p > limit ? limit : p;
	}


	//Cuts a mask down to the rectangle a material actually uses, and reports that
	//rectangle so the vertices can be remapped onto it.
	void CropMaskToPatch(std::vector<unsigned char>& mask, unsigned int& width, unsigned int& height,
		float minU, float maxU, float minV, float maxV,
		float& outU0, float& outV0, float& outU1, float& outV1)
	{
		if (mask.empty() || width == 0 || height == 0)
		{
			return;
		}

		//A little margin, so the very edge of a hole is not clipped by rounding
		const float padU = (maxU - minU) * 0.02f + 2.0f / width;
		const float padV = (maxV - minV) * 0.02f + 2.0f / height;

		int x0 = (int)((minU - padU) * width);
		int x1 = (int)((maxU + padU) * width) + 1;
		int y0 = (int)((minV - padV) * height);
		int y1 = (int)((maxV + padV) * height) + 1;

		if (x0 < 0) x0 = 0;
		if (y0 < 0) y0 = 0;
		if (x1 > (int)width) x1 = (int)width;
		if (y1 > (int)height) y1 = (int)height;

		//Round each side UP to a power of two, and slide the rectangle back inside the
		//texture if that pushed it over the edge.
		//
		//This is what a first attempt at cropping got wrong, and the reason it was
		//abandoned: an arbitrary rectangle leaves a DXT1 texture whose width is not a
		//multiple of four, and a loader that derives its row pitch from the width rather
		//than the block count then reads every row at the wrong offset. The holes were
		//all still present and every one of them was in the wrong place - which is
		//exactly how it looked in the showroom.
		int cropW = NextPow2AtMost(x1 - x0, (int)width);
		int cropH = NextPow2AtMost(y1 - y0, (int)height);

		if (x0 + cropW > (int)width)  x0 = (int)width - cropW;
		if (y0 + cropH > (int)height) y0 = (int)height - cropH;

		if (x0 < 0) x0 = 0;
		if (y0 < 0) y0 = 0;

		//Not worth it if the patch is the whole thing, or degenerate
		if (cropW < 4 || cropH < 4 || ((size_t)cropW * cropH) >= ((size_t)width * height))
		{
			return;
		}

		x1 = x0 + cropW;
		y1 = y0 + cropH;

		std::vector<unsigned char> cropped((size_t)cropW * cropH, 255);

		for (int y = 0; y < cropH; y++)
		{
			for (int x = 0; x < cropW; x++)
			{
				cropped[(size_t)y * cropW + x] = mask[(size_t)(y0 + y) * width + (x0 + x)];
			}
		}

		outU0 = (float)x0 / width;
		outU1 = (float)x1 / width;
		outV0 = (float)y0 / height;
		outV1 = (float)y1 / height;

		mask.swap(cropped);

		width = (unsigned int)cropW;
		height = (unsigned int)cropH;
	}


	//How much of a mask is actually cut away INSIDE the patch of it a material occupies.
	//
	//The stamp is one texture for the whole car, so counting holes across all of it says
	//nothing about any one part. The grille was handed a layer with 9,236 cut pixels in
	//16.7 million and took it - losing its own diffuse texture, which it needs, to gain a
	//cutout that was somewhere else entirely on the car.
	size_t CountCutInRegion(const std::vector<unsigned char>& mask,
		unsigned int width, unsigned int height,
		float minU, float maxU, float minV, float maxV, size_t* outRegionArea = nullptr)
	{
		if (mask.empty() || width == 0 || height == 0)
		{
			return 0;
		}

		//UVs can run outside 0..1 where a map tiles; clamp to what the texture holds
		int x0 = (int)(minU * width), x1 = (int)(maxU * width) + 1;
		int y0 = (int)(minV * height), y1 = (int)(maxV * height) + 1;

		if (x0 < 0) x0 = 0;
		if (y0 < 0) y0 = 0;
		if (x1 > (int)width) x1 = (int)width;
		if (y1 > (int)height) y1 = (int)height;

		size_t cut = 0;

		for (int y = y0; y < y1; y++)
		{
			for (int x = x0; x < x1; x++)
			{
				if (mask[(size_t)y * width + x] < 128) cut++;
			}
		}

		if (outRegionArea)
		{
			*outRegionArea = (size_t)(x1 > x0 ? x1 - x0 : 0) * (size_t)(y1 > y0 ? y1 - y0 : 0);
		}

		return cut;
	}


	//----------------------------------------------------------------------------------
	// DDS
	//
	// AC wants DDS. Every texture in every stock kn5 is one, and so is every texture in a
	// BeamNG export of this same car - 75 of them. We were embedding PNG, which Content
	// Manager's showroom loads happily through its own .NET image path while the game does
	// not, and that is exactly the split that showed up: cutouts visible in the showroom,
	// absent in game.
	//
	// Three ways out of here, in order of preference:
	//   PASS THROUGH  - Automation already hands over block-compressed data, so a header in
	//                   front of it is a complete DDS. Costs nothing and is smaller than
	//                   what we were doing, which decoded and re-encoded as PNG.
	//   BC1 FLAT      - a flat colour with a hard-edged mask, which is every stamp cutout.
	//                   One-bit alpha at half a byte per pixel, the same shape BeamNG ships.
	//   UNCOMPRESSED  - anything else, as plain A8R8G8B8.
	//----------------------------------------------------------------------------------

	void AppendU32(std::vector<unsigned char>& out, unsigned int value)
	{
		out.push_back((unsigned char)(value & 0xFF));
		out.push_back((unsigned char)((value >> 8) & 0xFF));
		out.push_back((unsigned char)((value >> 16) & 0xFF));
		out.push_back((unsigned char)((value >> 24) & 0xFF));
	}


	//The 128 byte header: magic plus a 124 byte DDS_HEADER. One mip level throughout -
	//BeamNG ships its stamp maps with exactly one, and a mip chain is what blurs a hard
	//cutout edge back into solid material.
	void BuildDdsHeader(std::vector<unsigned char>& out, unsigned int width, unsigned int height,
		const char* fourcc, unsigned int pitchOrLinear)
	{
		const bool compressed = fourcc != nullptr;

		out.push_back('D'); out.push_back('D'); out.push_back('S'); out.push_back(' ');

		AppendU32(out, 124);

		//CAPS | HEIGHT | WIDTH | PIXELFORMAT | MIPMAPCOUNT, plus LINEARSIZE or PITCH
		AppendU32(out, 0x1007 | 0x20000 | (compressed ? 0x80000 : 0x8));

		AppendU32(out, height);
		AppendU32(out, width);
		AppendU32(out, pitchOrLinear);
		AppendU32(out, 0);          //depth
		AppendU32(out, 1);          //mip count

		for (int i = 0; i < 11; i++)
		{
			AppendU32(out, 0);      //reserved
		}

		//DDS_PIXELFORMAT
		AppendU32(out, 32);

		if (compressed)
		{
			AppendU32(out, 0x4);    //DDPF_FOURCC
			out.push_back(fourcc[0]); out.push_back(fourcc[1]);
			out.push_back(fourcc[2]); out.push_back(fourcc[3]);

			AppendU32(out, 0);      //bit count
			AppendU32(out, 0); AppendU32(out, 0); AppendU32(out, 0); AppendU32(out, 0);
		}
		else
		{
			AppendU32(out, 0x41);   //DDPF_RGB | DDPF_ALPHAPIXELS
			AppendU32(out, 0);      //no fourcc
			AppendU32(out, 32);     //bits per pixel

			//A8R8G8B8, which sits in memory as B, G, R, A
			AppendU32(out, 0x00FF0000);
			AppendU32(out, 0x0000FF00);
			AppendU32(out, 0x000000FF);
			AppendU32(out, 0xFF000000);
		}

		AppendU32(out, 0x1000);     //DDSCAPS_TEXTURE
		AppendU32(out, 0); AppendU32(out, 0); AppendU32(out, 0);
		AppendU32(out, 0);          //reserved2
	}


	//A CARBON TWILL, DRAWN RATHER THAN IMPORTED.
	//
	//Automation gives carbon a smooth grey ramp for its colour and keeps the weave as relief in
	//a clear coat normal map. Four attempts at using that weave all failed for a different
	//reason each time, and none of them mattered: the pattern is generic, so drawing one and
	//keeping only Automation's TINT gets the same look with none of the dependencies.
	//
	//2/2 twill: warp and weft cross two over, two under, which is the diagonal a real carbon
	//panel shows. Each tow is shaded across its width so it reads as a rounded bundle, carries a
	//fine striation along its length for the filaments, and the tows passing underneath sit
	//darker than the ones on top.
	//HOW BRIGHT, AND HOW EVEN, measured off Kunos' own carbon rather than taken from the tint.
	//
	//Reported 2026-09-21 with a shot of a steering wheel: "standard carbon can still look quite
	//unnatural" - a light grey basket weave. The twill was drawn at the tint's own brightness,
	//and Automation's carbon tints are 464648 on most cars and 6C6C70 on the rest: Automation
	//renders those near black through its clear coat, and we drew them as they read.
	//
	//Kunos' standard weave, MAT_Carbon.dds - on the abarth, the 4c, both R8s and the M4 alike -
	//decodes to luminance 14 / 20 / 45 at p10 / median / p90. Ours was 29 / 44 / 63 at the usual
	//tint and 45 / 69 / 97 at the lighter one: two to three and a half times too bright, and too
	//EVEN, with p90 only 1.4 times the median against Kunos' 2.25 - a rounded bundle lit all the
	//way across instead of a dark weave with bright crowns.
	//
	//So the tint now decides only the HUE, the brightness is Kunos' - a median of 20 - and the
	//shading across a tow is squared, which puts p90 at 2.0 times the median. `specularAlpha`
	//writes the weave's highlights into the alpha as well, peaked like Kunos' (p50 22, p90 188),
	//for where the weave rides in a detail map; the diffuse copy keeps alpha opaque, since there
	//the alpha is read as a cutout.
	static const float WEAVE_MEDIAN = 20.0f;
	static const float WEAVE_LIT_MEDIAN_SQUARED = 0.403f;

	void BuildCarbonWeave(std::vector<unsigned char>& rgba, unsigned int size,
		unsigned char tr, unsigned char tg, unsigned char tb, bool specularAlpha = false)
	{
		rgba.assign((size_t)size * size * 4, 0);

		const float tintLum = 0.2126f * tr + 0.7152f * tg + 0.0722f * tb;
		const float gain = tintLum > 0.5f ? WEAVE_MEDIAN / (WEAVE_LIT_MEDIAN_SQUARED * tintLum) : 0.0f;

		//FOUR TOWS ACROSS THE TEXTURE, down from eight. Changed 2026-09-11 on a side-by-side
		//against Automation's own render: its cells are chunky and near-square, ours were fine
		//narrow dashes.
		//
		//THE OLD COMMENT HAD THE ARITHMETIC RIGHT AND THE CONCLUSION WRONG. Eight tows at the
		//GR3's measured 87.5 repeats per metre is 700 tows per metre - **1.43 mm each**. A real
		//3K carbon tow is about 3 mm and a 2/2 twill square is two of them. So the weave was
		//roughly twice as fine as the cloth it represents, which is why it read as a rash of
		//dashes rather than woven fabric.
		//
		//AND IT COMPOUNDED WITH THE BAKE. The stamp bake gets 2048 texels across a panel, so at
		//700 tows per metre a tow was drawn in **2.9 texels** - not enough for a rounded bundle
		//with filaments on it, whatever the source tile contains. Halving the tow count doubles
		//that to 5.9 while moving the tow to 2.86 mm, which is inside the real range. One change
		//fixes the scale and halves the sampling problem.
		//
		//FOUR IS THE FLOOR, not a tuning knob: a 2/2 twill's diagonal repeats every four tows,
		//so fewer than four cannot tile seamlessly. It also divides 256 exactly, which eight did
		//too and three would not.
		const unsigned int tows = 4;
		const unsigned int tow = size / tows;

		for (unsigned int y = 0; y < size; y++)
		{
			for (unsigned int x = 0; x < size; x++)
			{
				const unsigned int i = x / tow, j = y / tow;

				//Two over, two under, stepping along the diagonal
				const bool warpOnTop = ((i + j) % 4) < 2;

				//Position across the tow that is showing, 0..1
				const float across = warpOnTop
					? (float)(x % tow) / (float)tow
					: (float)(y % tow) / (float)tow;

				//And along it, for the filament striations
				const float along = warpOnTop
					? (float)(y % tow) / (float)tow
					: (float)(x % tow) / (float)tow;

				//Rounded bundle: brightest along the crown, falling away at both edges
				const float round = sinf(3.14159265f * across);

				//Filaments - a fine ripple that stays subtle
				const float fibre = 0.94f + 0.06f * sinf(along * 3.14159265f * 16.0f);

				//A tow passing underneath is in shadow
				const float lit = (warpOnTop ? 1.0f : 0.72f) * (0.45f + 0.55f * round) * fibre;

				const size_t p = ((size_t)y * size + x) * 4;
				const float shade = lit * lit * gain;

				const float cr = tr * shade, cg = tg * shade, cb = tb * shade;

				rgba[p + 0] = (unsigned char)(cr > 255.0f ? 255.0f : cr);
				rgba[p + 1] = (unsigned char)(cg > 255.0f ? 255.0f : cg);
				rgba[p + 2] = (unsigned char)(cb > 255.0f ? 255.0f : cb);

				if (specularAlpha)
				{
					//Peaked: nearly nothing in the gaps, strong on the crowns - lit to the fifth
					//puts p50 near 33 and p90 near 188, which is Kunos' shape
					const float spec = 316.0f * lit * lit * lit * lit * lit;
					rgba[p + 3] = (unsigned char)(spec > 255.0f ? 255.0f : spec);
				}
				else
				{
					rgba[p + 3] = 255;
				}
			}
		}
	}

	//A DDS with a full mipmap chain, by halving with a box filter.
	//
	//This is the difference between a tiled weave and a field of moire arcs. A texture
	//repeating a hundred times per metre, seen at a glancing angle, has many texels falling
	//inside one pixel; without smaller levels to read from, the sampler picks one of them
	//almost at random and the interference sweeps across the surface in bands.
	//
	//Used ONLY for the generated weave. Mipping every texture would grow the model by a third,
	//and the reference cars do the same thing - their tiled maps carry ten levels while their
	//untiled base carries none.
	//THE FLAKE PATTERN A METALLIC PAINT SPARKLES WITH.
	//
	//Measured off Kunos' own metal_detail.dds, which the mx5's paint points txDetail at: 512 square,
	//its RGB ONE FLAT COLOUR and its ALPHA loud noise - 250 distinct values, neighbouring texels
	//122 apart on average. The pattern is therefore in the alpha, and it is the DETAIL slot that
	//carries it, which is what makes it work at all: txDetail is sampled at detailUVMultiplier, 35
	//times across a panel, so flakes come out a millimetre wide instead of the centimetre blobs a
	//body-wide texture gives. That is the same fault Content Manager's paint shop shows on our cars,
	//and the reason it does.
	//
	//The paint's own diffuse alpha is the other half: on the same car it is SMOOTH, one count of
	//spread per block, which is an amount rather than a pattern. So the pattern is shared by the
	//whole car and each colour says how much of it it wants - see where the swatch is built.
	//
	//Sparse and bright rather than even: a flake catches the light or it does not. The mean lands
	//near Kunos' own once the specks are counted.
	//THE WARNING LAMP SYMBOLS, DRAWN HERE BECAUSE NOBODY ELSE WILL.
	//
	//Automation gives a dash lamp a 2x2 BLACK texture and no other map at all - the icon is
	//artwork the mod declares on BeamNG's side, and the geometry report prints `other:-` for
	//every one of them. So an exported lamp had nothing to light, and three attempts at
	//lighting it produced, in order: a black box, a white box, and CSP's own icon set printing
	//the WORD "ATTENTION" across the panel, because a scriptable display cannot reach the icon
	//atlas the apps use. What is left is to draw them, which is what this does.
	//
	//Coverage only - the alpha the texture carries. The colour arrives at runtime as the
	//material's emissive, which is also what makes it a lamp rather than a sticker.
	struct IconArt
	{
		//Four by four per texel. These are read at a glance, on a curved panel, at whatever
		//size the fixture happens to be, and a jagged arrow reads as a smudge.
		static const unsigned int SS = 4;

		std::vector<float> cov;
		unsigned int size;

		explicit IconArt(unsigned int s)
			: cov((size_t)s * SS * (size_t)s * SS, 0.0f), size(s)
		{
		}

		unsigned int Wide() const
		{
			return size * SS;
		}

		//One polygon, scanline filled. Points are x,y pairs in 0..1.
		void Fill(const float* pts, size_t count)
		{
			if (count < 3)
			{
				return;
			}

			const float n = (float)Wide();

			float lo = pts[1], hi = pts[1];

			for (size_t k = 1; k < count; k++)
			{
				lo = pts[k * 2 + 1] < lo ? pts[k * 2 + 1] : lo;
				hi = pts[k * 2 + 1] > hi ? pts[k * 2 + 1] : hi;
			}

			int y0 = (int)(lo * n);
			int y1 = (int)(hi * n) + 1;

			y0 = y0 < 0 ? 0 : y0;
			y1 = y1 > (int)Wide() - 1 ? (int)Wide() - 1 : y1;

			std::vector<float> crossings;

			for (int y = y0; y <= y1; y++)
			{
				const float cy = (float)y + 0.5f;

				crossings.clear();

				for (size_t k = 0; k < count; k++)
				{
					const size_t j = (k + 1) % count;

					const float ax = pts[k * 2] * n, ay = pts[k * 2 + 1] * n;
					const float bx = pts[j * 2] * n, by = pts[j * 2 + 1] * n;

					if ((ay <= cy && cy < by) || (by <= cy && cy < ay))
					{
						crossings.push_back(ax + (cy - ay) * (bx - ax) / (by - ay));
					}
				}

				std::sort(crossings.begin(), crossings.end());

				for (size_t k = 0; k + 1 < crossings.size(); k += 2)
				{
					int x0 = (int)ceilf(crossings[k]);
					int x1 = (int)floorf(crossings[k + 1]);

					x0 = x0 < 0 ? 0 : x0;
					x1 = x1 > (int)Wide() - 1 ? (int)Wide() - 1 : x1;

					for (int x = x0; x <= x1; x++)
					{
						cov[(size_t)y * Wide() + x] = 1.0f;
					}
				}
			}
		}

		void Disc(float cx, float cy, float r)
		{
			float pts[2 * 28];

			for (int k = 0; k < 28; k++)
			{
				const float a = 6.2831853f * (float)k / 28.0f;

				pts[k * 2] = cx + r * cosf(a);
				pts[k * 2 + 1] = cy + r * sinf(a);
			}

			Fill(pts, 28);
		}

		//A thick polyline: a quad per segment, and a disc at each joint so corners are not
		//notched. `closed` joins the last point back to the first.
		void Stroke(const float* pts, size_t count, float width, bool closed = false)
		{
			const float half = width * 0.5f;
			const size_t last = closed ? count : count - 1;

			for (size_t k = 0; k < last; k++)
			{
				const size_t j = (k + 1) % count;

				const float ax = pts[k * 2], ay = pts[k * 2 + 1];
				const float bx = pts[j * 2], by = pts[j * 2 + 1];

				const float dx = bx - ax, dy = by - ay;
				const float len = sqrtf(dx * dx + dy * dy);

				if (len < 1e-6f)
				{
					continue;
				}

				const float nx = -dy / len * half, ny = dx / len * half;

				const float quad[8] =
				{
					ax + nx, ay + ny, bx + nx, by + ny, bx - nx, by - ny, ax - nx, ay - ny
				};

				Fill(quad, 4);
			}

			for (size_t k = 0; k < count; k++)
			{
				Disc(pts[k * 2], pts[k * 2 + 1], half);
			}
		}

		void Ring(float cx, float cy, float r, float width)
		{
			float pts[2 * 41];

			for (int k = 0; k <= 40; k++)
			{
				const float a = 6.2831853f * (float)k / 40.0f;

				pts[k * 2] = cx + r * cosf(a);
				pts[k * 2 + 1] = cy + r * sinf(a);
			}

			Stroke(pts, 41, width);
		}

		//The supersamples averaged down to one coverage value per texel
		float At(unsigned int x, unsigned int y) const
		{
			float total = 0.0f;

			for (unsigned int j = 0; j < SS; j++)
			{
				for (unsigned int i = 0; i < SS; i++)
				{
					total += cov[(size_t)(y * SS + j) * Wide() + x * SS + i];
				}
			}

			return total / (float)(SS * SS);
		}
	};


	//A stroked alphabet, for the two lamps with no symbol anyone would recognise. ABS is three
	//letters on a real dash as well, and ESC beats a car-and-skid-marks drawn this small.
	bool IconLetter(IconArt& art, char ch, float x0, float wide, float y0, float tall)
	{
		//Each glyph is one or more polylines in a 0..1 box
		struct Glyph { char ch; int paths; int counts[3]; float pts[3][16]; };

		static const Glyph GLYPHS[] =
		{
			{ 'A', 2, { 3, 2, 0 }, { { 0.10f, 1.0f, 0.50f, 0.0f, 0.90f, 1.0f },
				{ 0.25f, 0.62f, 0.75f, 0.62f }, { 0 } } },
			{ 'B', 3, { 2, 4, 4 }, { { 0.15f, 0.0f, 0.15f, 1.0f },
				{ 0.15f, 0.0f, 0.62f, 0.08f, 0.62f, 0.42f, 0.15f, 0.50f },
				{ 0.15f, 0.50f, 0.70f, 0.58f, 0.70f, 0.92f, 0.15f, 1.0f } } },
			{ 'S', 1, { 8, 0, 0 }, { { 0.82f, 0.12f, 0.50f, 0.0f, 0.18f, 0.12f, 0.18f, 0.38f,
				0.82f, 0.62f, 0.82f, 0.88f, 0.50f, 1.0f, 0.18f, 0.88f }, { 0 }, { 0 } } },
			{ 'E', 2, { 4, 2, 0 }, { { 0.84f, 0.0f, 0.16f, 0.0f, 0.16f, 1.0f, 0.84f, 1.0f },
				{ 0.16f, 0.50f, 0.68f, 0.50f }, { 0 } } },
			{ 'C', 1, { 6, 0, 0 }, { { 0.84f, 0.14f, 0.50f, 0.0f, 0.16f, 0.22f, 0.16f, 0.78f,
				0.50f, 1.0f, 0.84f, 0.86f }, { 0 }, { 0 } } }
		};

		for (size_t g = 0; g < sizeof(GLYPHS) / sizeof(GLYPHS[0]); g++)
		{
			if (GLYPHS[g].ch != ch)
			{
				continue;
			}

			for (int path = 0; path < GLYPHS[g].paths; path++)
			{
				float placed[16];

				for (int k = 0; k < GLYPHS[g].counts[path]; k++)
				{
					placed[k * 2] = x0 + GLYPHS[g].pts[path][k * 2] * wide;
					placed[k * 2 + 1] = y0 + GLYPHS[g].pts[path][k * 2 + 1] * tall;
				}

				art.Stroke(placed, (size_t)GLYPHS[g].counts[path], 0.075f);
			}

			return true;
		}

		return false;
	}


	void IconWord(IconArt& art, const char* word)
	{
		const size_t len = strlen(word);
		const float gap = 0.06f;
		const float each = (1.0f - gap * (float)(len + 1)) / (float)len;

		for (size_t k = 0; k < len; k++)
		{
			IconLetter(art, word[k], gap + (float)k * (each + gap), each, 0.28f, 0.44f);
		}
	}


	//WHICH SYMBOL A LAMP GETS. Keyed on the same fragments of Automation's material names that
	//the ext_config writer wires the conditions to - see WriteTellTales - so the two agree on
	//what a lamp IS, each answering its own half of it.
	const char* TellTaleSymbol(const std::string& name)
	{
		std::string lower = name;

		for (size_t i = 0; i < lower.size(); i++)
		{
			lower[i] = (char)tolower((unsigned char)lower[i]);
		}

		struct Row { const char* fragment; const char* symbol; };

		static const Row ROWS[] =
		{
			{ "signal_l", "arrowL" }, { "signal_r", "arrowR" }, { "hazard", "hazard" },
			{ "highbeam", "mainbeam" }, { "lowbeam", "dippedbeam" }, { "lowfuel", "fuel" },
			{ "pbrake", "brake" }, { "parking", "brake" }, { "abs", "ABS" },
			{ "esc", "ESC" }, { "tcs", "ESC" }, { "traction", "ESC" },
			{ "battery", "battery" }, { "lowpressure", "oil" }, { "oil", "oil" },
			{ "checkengine", "engine" }
		};

		for (size_t k = 0; k < sizeof(ROWS) / sizeof(ROWS[0]); k++)
		{
			if (lower.find(ROWS[k].fragment) != std::string::npos)
			{
				return ROWS[k].symbol;
			}
		}

		return nullptr;
	}


	void DrawTellTaleSymbol(IconArt& art, const char* symbol)
	{
		if (strcmp(symbol, "arrowL") == 0 || strcmp(symbol, "arrowR") == 0)
		{
			const bool flip = strcmp(symbol, "arrowR") == 0;

			float pts[14] =
			{
				0.06f, 0.50f, 0.42f, 0.16f, 0.42f, 0.38f,
				0.94f, 0.38f, 0.94f, 0.62f, 0.42f, 0.62f, 0.42f, 0.84f
			};

			if (flip)
			{
				for (int k = 0; k < 7; k++)
				{
					pts[k * 2] = 1.0f - pts[k * 2];
				}
			}

			art.Fill(pts, 7);
		}
		else if (strcmp(symbol, "hazard") == 0)
		{
			//Two nested triangles, which is the symbol itself
			const float scales[2] = { 1.0f, 0.52f };

			for (int s = 0; s < 2; s++)
			{
				const float base[6] = { 0.5f, 0.10f, 0.94f, 0.86f, 0.06f, 0.86f };
				float pts[6];

				for (int k = 0; k < 3; k++)
				{
					pts[k * 2] = 0.5f + (base[k * 2] - 0.5f) * scales[s];
					pts[k * 2 + 1] = 0.56f + (base[k * 2 + 1] - 0.56f) * scales[s];
				}

				art.Stroke(pts, 3, s == 0 ? 0.085f : 0.075f, true);
			}
		}
		else if (strcmp(symbol, "mainbeam") == 0 || strcmp(symbol, "dippedbeam") == 0)
		{
			//THE RAYS ARE THE DIFFERENCE. Main beam's run level, dipped beam's slope down,
			//and that is how the two are told apart on any dash in the world.
			const bool dipped = strcmp(symbol, "dippedbeam") == 0;

			float body[2 * 22];
			int count = 0;

			body[count * 2] = 0.40f;
			body[count * 2 + 1] = 0.14f;
			count++;

			for (int t = 0; t <= 20; t++)
			{
				const float a = -1.5707963f + 3.1415926f * (float)t / 20.0f;

				body[count * 2] = 0.40f - 0.30f * cosf(a);
				body[count * 2 + 1] = 0.50f + 0.36f * sinf(a);
				count++;
			}

			art.Fill(body, (size_t)count);

			for (int k = 0; k < 4; k++)
			{
				const float y = 0.18f + (float)k * 0.20f;
				const float drop = dipped ? 0.22f : 0.0f;
				const float ray[4] = { 0.52f, y, 0.94f, y + drop };

				art.Stroke(ray, 2, 0.075f);
			}
		}
		else if (strcmp(symbol, "fuel") == 0)
		{
			const float pump[8] = { 0.10f, 0.86f, 0.10f, 0.18f, 0.56f, 0.18f, 0.56f, 0.86f };
			const float base[4] = { 0.04f, 0.90f, 0.62f, 0.90f };
			const float window[8] = { 0.18f, 0.28f, 0.48f, 0.28f, 0.48f, 0.46f, 0.18f, 0.46f };
			const float hose[8] = { 0.56f, 0.34f, 0.74f, 0.34f, 0.74f, 0.66f, 0.66f, 0.66f };

			art.Stroke(pump, 4, 0.085f);
			art.Stroke(base, 2, 0.085f);
			art.Fill(window, 4);
			art.Stroke(hose, 4, 0.075f);
			art.Disc(0.64f, 0.24f, 0.085f);
		}
		else if (strcmp(symbol, "brake") == 0)
		{
			//ISO's brake warning is an exclamation mark in a circle, and has been since 1978
			const float bar[4] = { 0.5f, 0.26f, 0.5f, 0.58f };

			art.Ring(0.5f, 0.5f, 0.38f, 0.085f);
			art.Stroke(bar, 2, 0.10f);
			art.Disc(0.5f, 0.72f, 0.062f);
		}
		else if (strcmp(symbol, "battery") == 0)
		{
			const float box[8] = { 0.10f, 0.34f, 0.90f, 0.34f, 0.90f, 0.80f, 0.10f, 0.80f };
			const float postL[8] = { 0.22f, 0.24f, 0.36f, 0.24f, 0.36f, 0.34f, 0.22f, 0.34f };
			const float postR[8] = { 0.64f, 0.24f, 0.78f, 0.24f, 0.78f, 0.34f, 0.64f, 0.34f };
			const float minus[4] = { 0.22f, 0.57f, 0.38f, 0.57f };
			const float plusA[4] = { 0.62f, 0.57f, 0.78f, 0.57f };
			const float plusB[4] = { 0.70f, 0.49f, 0.70f, 0.65f };

			art.Stroke(box, 4, 0.075f, true);
			art.Fill(postL, 4);
			art.Fill(postR, 4);
			art.Stroke(minus, 2, 0.065f);
			art.Stroke(plusA, 2, 0.065f);
			art.Stroke(plusB, 2, 0.065f);
		}
		else if (strcmp(symbol, "oil") == 0)
		{
			const float can[10] = { 0.10f, 0.52f, 0.52f, 0.52f, 0.58f, 0.62f, 0.58f, 0.78f,
				0.10f, 0.78f };
			const float spout[4] = { 0.52f, 0.56f, 0.86f, 0.38f };
			const float cap[8] = { 0.16f, 0.44f, 0.30f, 0.44f, 0.30f, 0.52f, 0.16f, 0.52f };
			const float drop[6] = { 0.80f, 0.60f, 0.88f, 0.74f, 0.72f, 0.74f };

			art.Fill(can, 5);
			art.Stroke(spout, 2, 0.075f);
			art.Fill(cap, 4);
			art.Fill(drop, 3);
			art.Disc(0.80f, 0.74f, 0.08f);
		}
		else if (strcmp(symbol, "engine") == 0)
		{
			const float block[20] = { 0.14f, 0.42f, 0.30f, 0.42f, 0.30f, 0.32f, 0.56f, 0.32f,
				0.56f, 0.42f, 0.68f, 0.42f, 0.68f, 0.34f, 0.86f, 0.34f, 0.86f, 0.72f,
				0.14f, 0.72f };
			const float pulley[8] = { 0.06f, 0.48f, 0.14f, 0.48f, 0.14f, 0.62f, 0.06f, 0.62f };
			const float cap[8] = { 0.34f, 0.24f, 0.44f, 0.24f, 0.44f, 0.32f, 0.34f, 0.32f };

			art.Fill(block, 10);
			art.Fill(pulley, 4);
			art.Fill(cap, 4);
		}
		else
		{
			IconWord(art, symbol);
		}
	}


	//Declared here and answered further down, beside the classifier it belongs with
	bool IsTellTaleMaterial(const std::string& n);


	//EVERY LAMP'S SYMBOL, IN ONE SHEET LAID OUT BY THEIR OWN UVS.
	//
	//The quads index different corners of the mod's icon sheet - which we do not have - so
	//drawing each symbol at that quad's own uv rectangle puts it exactly where the lamp already
	//looks. One texture serves all of them, and a lamp whose material means nothing to us is
	//simply left empty, which alpha tests away to nothing rather than showing a box.
	//
	//Returns how many symbols were drawn.
	int BuildTellTaleAtlas(std::vector<unsigned char>& rgba, unsigned int size,
		const AuExpKn5::Model& model)
	{
		rgba.assign((size_t)size * size * 4, 0);

		int drawn = 0;

		for (size_t m = 0; m < model.materials.size(); m++)
		{
			const char* symbol = IsTellTaleMaterial(model.materials[m].name)
				? TellTaleSymbol(model.materials[m].name) : nullptr;

			if (symbol == nullptr)
			{
				continue;
			}

			//The quad's own corner of the sheet
			float u0 = 2.0f, u1 = -1.0f, v0 = 2.0f, v1 = -1.0f;

			for (size_t q = 0; q < model.parts.size(); q++)
			{
				if (model.parts[q].material != (int)m)
				{
					continue;
				}

				for (size_t k = 0; k < model.parts[q].vertices.size(); k++)
				{
					const float u = model.parts[q].vertices[k].u;
					const float v = model.parts[q].vertices[k].v;

					u0 = u < u0 ? u : u0;
					u1 = u > u1 ? u : u1;
					v0 = v < v0 ? v : v0;
					v1 = v > v1 ? v : v1;
				}
			}

			if (u1 <= u0 || v1 <= v0)
			{
				continue;
			}

			const float px0 = u0 * (float)size, px1 = u1 * (float)size;
			const float py0 = v0 * (float)size, py1 = v1 * (float)size;

			//SQUARE AND CENTRED IN THE TILE. The quads are not square, and a symbol stretched
			//to fill one reads as a smear; a fifth of the shorter side is left as a margin.
			const float wide = px1 - px0, tall = py1 - py0;
			const float side = (wide < tall ? wide : tall) * 0.80f;

			if (side < 4.0f)
			{
				continue;
			}

			IconArt art((unsigned int)side);

			DrawTellTaleSymbol(art, symbol);

			const int ox = (int)((px0 + px1) * 0.5f - side * 0.5f);
			const int oy = (int)((py0 + py1) * 0.5f - side * 0.5f);

			for (unsigned int y = 0; y < art.size; y++)
			{
				for (unsigned int x = 0; x < art.size; x++)
				{
					const int ax = ox + (int)x;
					const int ay = oy + (int)y;

					if (ax < 0 || ay < 0 || ax >= (int)size || ay >= (int)size)
					{
						continue;
					}

					const float a = art.At(x, y);

					if (a <= 0.0f)
					{
						continue;
					}

					const size_t at = ((size_t)ay * size + ax) * 4;

					//WHITE, and the lamp's own colour arrives as its emissive. One sheet then
					//serves a green indicator and a red brake lamp alike.
					rgba[at + 0] = 255;
					rgba[at + 1] = 255;
					rgba[at + 2] = 255;

					const unsigned int had = rgba[at + 3];
					const unsigned int now = (unsigned int)(a * 255.0f + 0.5f);

					rgba[at + 3] = (unsigned char)(now > had ? now : had);
				}
			}

			drawn++;
		}

		return drawn;
	}


	void BuildFlakePattern(std::vector<unsigned char>& rgba, unsigned int size)
	{
		rgba.assign((size_t)size * size * 4, 0);

		//A hash rather than rand(), so the same car exports the same flakes twice running
		for (unsigned int y = 0; y < size; y++)
		{
			for (unsigned int x = 0; x < size; x++)
			{
				unsigned int h = x * 374761393u + y * 668265263u;
				h = (h ^ (h >> 13)) * 1274126177u;
				h = h ^ (h >> 16);

				const unsigned int roll = h % 1000u;

				//Four per cent of texels are a flake catching the light, another eight a dull
				//one, and the rest the dark ground between them.
				unsigned char a = (unsigned char)(12 + (h >> 24) % 12);

				if (roll < 40)
				{
					a = (unsigned char)(200 + (h >> 8) % 56);
				}
				else if (roll < 120)
				{
					a = (unsigned char)(90 + (h >> 16) % 70);
				}

				const size_t at = ((size_t)y * size + x) * 4;

				//Neutral in colour: the paint's own tint is in the diffuse, and Kunos' detail RGB
				//plays no part in it - theirs is a dark orange under every colour of car they ship.
				rgba[at + 0] = 127;
				rgba[at + 1] = 127;
				rgba[at + 2] = 127;
				rgba[at + 3] = a;
			}
		}
	}


	//THE PAINT'S OWN DETAIL MAP: its colour in the rgb, its flake in the alpha.
	//
	//This is the arrangement every paint-shop car in the fleet uses, and it was read off one
	//rather than reasoned about. aston_martin_v12_2010 ships nine skins Content Manager
	//generated, each with the colour it was asked for recorded beside it in cm_skin.json:
	//
	//    asked #021109  ->  metal_detail.dds rgb (2, 17, 9),  alpha 57..255
	//    asked #800306  ->  metal_detail.dds rgb (128, 3, 6), alpha 57..255
	//
	//So CM writes the colour STRAIGHT into the detail map, one to one, and puts its flake in
	//that map's alpha - which is also what the alpha is for, per the shader: it varies the
	//specular falloff, and varying specular at that frequency IS a sparkle.
	//
	//The diffuse behind it is then a neutral mid grey with an EMPTY alpha, because the detail
	//multiplies at double strength: 0.5 x colour x 2 is the colour back again. Kunos' own
	//paint works the same way - the mx5's Skin_00 is grey and its red comes from the detail
	//map - which is why a car whose colour lives in the diffuse could never take CM's slider.
	//
	//`amount` is Automation's MasterFlake, 0 to 1. It scales the pattern's VARIANCE about its
	//own mean rather than the alpha itself: a paint with no flake then has the same average
	//specular as one with plenty, and only loses the sparkle.
	//A CARBON PAINT'S DETAIL MAP: the same twill carbon draws, in the paint's fibre colour, with
	//the tows' crowns carrying more specular than the gaps between them. It takes the place of a
	//paint's flake map, and it multiplies against the same neutral swatch - so the colour here is
	//the colour on the car, exactly as it is for a paint.
	void BuildFibreDetail(std::vector<unsigned char>& rgba, unsigned int size,
		unsigned char r, unsigned char g, unsigned char b)
	{
		BuildCarbonWeave(rgba, size, r, g, b, true);
	}


	void BuildPaintDetail(std::vector<unsigned char>& rgba, unsigned int size,
		unsigned char r, unsigned char g, unsigned char b, float amount)
	{
		BuildFlakePattern(rgba, size);

		//The pattern's own mean, counted rather than assumed, so this stays right if the
		//pattern is ever retuned
		double total = 0.0;

		for (size_t at = 3; at < rgba.size(); at += 4)
		{
			total += rgba[at];
		}

		const float mean = (float)(total / (double)(rgba.size() / 4));

		if (amount < 0.0f)
		{
			amount = 0.0f;
		}

		if (amount > 1.0f)
		{
			amount = 1.0f;
		}

		for (size_t at = 0; at + 3 < rgba.size(); at += 4)
		{
			const float lifted = mean + ((float)rgba[at + 3] - mean) * amount;

			rgba[at + 0] = r;
			rgba[at + 1] = g;
			rgba[at + 2] = b;
			rgba[at + 3] = (unsigned char)(lifted < 0.0f ? 0.0f : (lifted > 255.0f ? 255.0f : lifted));
		}
	}


	//THE CABIN'S GRAIN - a detail map for the plastic, the fabric and the leather.
	//
	//Reported 2026-09-21 with a tester's bus and then the 1000R showcar: the interior looks much
	//worse in AC than in Automation. Measured on the 1000R, 83% of the cabin's surface was a flat
	//swatch on ksPerPixel / ksPerPixelAT - one colour, a weak broad highlight, nothing else - and
	//Automation had sent nothing more, since its interior plastics are a tint and a shader.
	//
	//Kunos' cabins are not built like that. Over the ks_* cars, 71% of cabin materials are on
	//ksPerPixelMultiMap and 68% switch a DETAIL MAP on: a small grain texture tiled across the
	//surface, its colour multiplied in and its alpha varying the specular. PlasticDetail.dds on
	//89 plastics, alcnt.dds on 50 alcantaras, leather*.dds on nearly every leather. That grain is
	//what stops a dashboard reading as a flat colour, and it is exactly what these lacked.
	//
	//These are drawn, not copied - nothing Kunos-derived goes into an export - and held to the
	//statistics of Kunos' own, decoded from the installed cars (see tools/test_cabingrain.py):
	//
	//                    luminance p10 / p50 / p90     alpha p10 / p50 / p90
	//    PlasticDetail        flat 92                      57 /  99 / 144   (abarth 595ss)
	//    alcnt               126 / 167 / 196              123 / 179 / 218   (huracan gt3)
	//    leather              48 /  60 /  78               18 /  44 /  76   (abarth 595ss)
	//
	//THE COLOUR SITS AT WHITE, NOT MID GREY, and only ever darkens a little. Mid grey is neutral
	//for PAINT, whose detail reads at double strength with isAdditive 2; the cabin is written
	//isAdditive 0, where the detail multiplies straight through - so the first version, at a
	//median of 127, halved every cabin colour. Reported 2026-09-21 on the 1000R showcar: its
	//near-white alcantara (tint 200) came out mid grey. Kunos' own colour spread was copied too,
	//and on a light seat that read as speckled stone; theirs is authored against a diffuse map
	//made to suit it, ours multiplies a flat tint. So the colour carries only a faint texture -
	//a few percent - and the grain lives mostly in the alpha, as Kunos' measured.
	//
	//Every field here is tileable - the lattices wrap at the texture's edge - because it repeats
	//dozens of times across a dashboard and a seam would draw a grid over the whole cabin.
	unsigned int GrainHash(unsigned int x, unsigned int y, unsigned int seed)
	{
		unsigned int h = x * 374761393u + y * 668265263u + seed * 2246822519u;
		h = (h ^ (h >> 13)) * 1274126177u;
		return h ^ (h >> 16);
	}

	//Smooth value noise over a lattice of `period` cells, wrapping. x and y are in cells.
	float GrainValue(float x, float y, int period, unsigned int seed)
	{
		const int x0 = (int)floorf(x), y0 = (int)floorf(y);
		float fx = x - (float)x0, fy = y - (float)y0;
		fx = fx * fx * (3.0f - 2.0f * fx);
		fy = fy * fy * (3.0f - 2.0f * fy);

		float corner[4];

		for (int k = 0; k < 4; k++)
		{
			const int cx = (((x0 + (k & 1)) % period) + period) % period;
			const int cy = (((y0 + (k >> 1)) % period) + period) % period;
			corner[k] = (float)(GrainHash((unsigned int)cx, (unsigned int)cy, seed) & 0xffffu) / 65535.0f;
		}

		const float top = corner[0] + (corner[1] - corner[0]) * fx;
		const float bottom = corner[2] + (corner[3] - corner[2]) * fx;

		return top + (bottom - top) * fy;
	}

	//Pebbles: one point per cell, jittered, and how far this texel sits from the crease between
	//its nearest two - high on a pebble's crown, zero in the crease. Wraps like the noise.
	float GrainPebble(float x, float y, int period, unsigned int seed)
	{
		const int x0 = (int)floorf(x), y0 = (int)floorf(y);
		float first = 1e9f, second = 1e9f;

		for (int dy = -1; dy <= 1; dy++)
		{
			for (int dx = -1; dx <= 1; dx++)
			{
				const int cx = x0 + dx, cy = y0 + dy;
				const unsigned int h = GrainHash((unsigned int)(((cx % period) + period) % period),
					(unsigned int)(((cy % period) + period) % period), seed);
				const float px = (float)cx + 0.15f + 0.7f * (float)(h & 0xffffu) / 65535.0f;
				const float py = (float)cy + 0.15f + 0.7f * (float)(h >> 16) / 65535.0f;
				const float d = sqrtf((px - x) * (px - x) + (py - y) * (py - y));

				if (d < first)
				{
					second = first;
					first = d;
				}
				else if (d < second)
				{
					second = d;
				}
			}
		}

		return second - first;
	}

	//Remap a field onto a distribution by RANK, so the finished texture has exactly the
	//percentiles asked for whatever the raw field looked like - the shape comes from the field,
	//the statistics from the target.
	void GrainToQuantiles(const std::vector<float>& field, float p10, float p50, float p90,
		std::vector<unsigned char>& out)
	{
		const size_t n = field.size();
		std::vector<size_t> order(n);

		for (size_t k = 0; k < n; k++)
		{
			order[k] = k;
		}

		std::sort(order.begin(), order.end(),
			[&field](size_t a, size_t b) { return field[a] < field[b]; });

		float lo = p10 - (p50 - p10) * 0.5f, hi = p90 + (p90 - p50) * 0.5f;
		lo = lo < 0.0f ? 0.0f : lo;
		hi = hi > 255.0f ? 255.0f : hi;

		const float qs[5] = { 0.0f, 0.1f, 0.5f, 0.9f, 1.0f };
		const float vs[5] = { lo, p10, p50, p90, hi };

		out.assign(n, 0);

		for (size_t r = 0; r < n; r++)
		{
			const float q = ((float)r + 0.5f) / (float)n;
			int s = 0;

			while (s < 3 && q > qs[s + 1])
			{
				s++;
			}

			const float t = (q - qs[s]) / (qs[s + 1] - qs[s]);
			const float v = vs[s] + (vs[s + 1] - vs[s]) * t;

			out[order[r]] = (unsigned char)(v < 0.0f ? 0.0f : (v > 255.0f ? 255.0f : v + 0.5f));
		}
	}

	//kind: 1 plastic (and rubber), 2 fabric (alcantara, suede, carpet), 3 leather (and vinyl)
	void BuildCabinGrain(std::vector<unsigned char>& rgba, unsigned int size, int kind)
	{
		const int n = (int)size;
		std::vector<float> field((size_t)n * n);

		for (int y = 0; y < n; y++)
		{
			for (int x = 0; x < n; x++)
			{
				const float u = (float)x / (float)n, v = (float)y / (float)n;
				float f;

				if (kind == 3)
				{
					//Pebbles about ten texels across, with a little tooth on top
					f = GrainPebble(u * 26.0f, v * 26.0f, 26, 31u)
						+ 0.12f * GrainValue(u * 128.0f, v * 128.0f, 128, 37u);
				}
				else if (kind == 2)
				{
					//A nap: very fine, with a faint cloudiness where it lies differently
					f = 0.85f * GrainValue(u * 128.0f, v * 128.0f, 128, 23u)
						+ 0.15f * GrainValue(u * 32.0f, v * 32.0f, 32, 29u);
				}
				else
				{
					//A moulded stipple over a gentle mottle
					f = 0.65f * GrainValue(u * 64.0f, v * 64.0f, 64, 11u)
						+ 0.35f * GrainValue(u * 16.0f, v * 16.0f, 16, 17u);
				}

				field[(size_t)y * n + x] = f;
			}
		}

		struct Target { float c10, c50, c90, a10, a50, a90; };

		//Colour near white - see above; alpha as Kunos' measured
		static const Target targets[4] =
		{
			{ 248.0f, 252.0f, 255.0f,  57.0f,  99.0f, 144.0f },   //(unused)
			{ 248.0f, 252.0f, 255.0f,  57.0f,  99.0f, 144.0f },   //plastic: PlasticDetail's colour is flat
			{ 236.0f, 246.0f, 255.0f, 123.0f, 179.0f, 218.0f },   //fabric: a faint nap
			{ 232.0f, 245.0f, 255.0f,  18.0f,  44.0f,  76.0f },   //leather: creases a shade darker
		};

		const Target& t = targets[kind >= 1 && kind <= 3 ? kind : 1];

		std::vector<unsigned char> colour, alpha;
		GrainToQuantiles(field, t.c10, t.c50, t.c90, colour);
		GrainToQuantiles(field, t.a10, t.a50, t.a90, alpha);

		rgba.assign((size_t)n * n * 4, 0);

		for (size_t k = 0; k < (size_t)n * n; k++)
		{
			rgba[k * 4 + 0] = colour[k];
			rgba[k * 4 + 1] = colour[k];
			rgba[k * 4 + 2] = colour[k];
			rgba[k * 4 + 3] = alpha[k];
		}
	}


	bool BuildDdsMipped(std::vector<unsigned char>& out,
		std::vector<unsigned char> level, unsigned int width, unsigned int height)
	{
		if (width == 0 || height == 0 || level.size() < (size_t)width * height * 4)
		{
			return false;
		}

		std::vector<std::vector<unsigned char> > levels;
		unsigned int w = width, h = height;

		levels.push_back(level);

		while (w > 1 || h > 1)
		{
			const unsigned int nw = w > 1 ? w / 2 : 1;
			const unsigned int nh = h > 1 ? h / 2 : 1;

			std::vector<unsigned char> next((size_t)nw * nh * 4);

			for (unsigned int y = 0; y < nh; y++)
			{
				const unsigned int y0 = (2 * y < h - 1) ? 2 * y : h - 1;
				const unsigned int y1 = (2 * y + 1 < h) ? 2 * y + 1 : y0;

				for (unsigned int x = 0; x < nw; x++)
				{
					const unsigned int x0 = (2 * x < w - 1) ? 2 * x : w - 1;
					const unsigned int x1 = (2 * x + 1 < w) ? 2 * x + 1 : x0;

					for (int c = 0; c < 4; c++)
					{
						const unsigned int s =
							  level[((size_t)y0 * w + x0) * 4 + c]
							+ level[((size_t)y0 * w + x1) * 4 + c]
							+ level[((size_t)y1 * w + x0) * 4 + c]
							+ level[((size_t)y1 * w + x1) * 4 + c];

						next[((size_t)y * nw + x) * 4 + c] = (unsigned char)((s + 2) / 4);
					}
				}
			}

			levels.push_back(next);
			level.swap(next);
			w = nw;
			h = nh;
		}

		out.clear();

		BuildDdsHeader(out, width, height, nullptr, width * 4);

		//DDSD_MIPMAPCOUNT, the level count, and DDSCAPS_COMPLEX | DDSCAPS_MIPMAP
		unsigned int flags = 0;
		memcpy(&flags, &out[8], 4);
		flags |= 0x00020000u;
		memcpy(&out[8], &flags, 4);

		const unsigned int count = (unsigned int)levels.size();
		memcpy(&out[28], &count, 4);

		unsigned int caps = 0;
		memcpy(&caps, &out[108], 4);
		caps |= 0x8u | 0x400000u;
		memcpy(&out[108], &caps, 4);

		for (size_t L = 0; L < levels.size(); L++)
		{
			const std::vector<unsigned char>& src = levels[L];

			for (size_t p = 0; p + 3 < src.size(); p += 4)
			{
				out.push_back(src[p + 2]);
				out.push_back(src[p + 1]);
				out.push_back(src[p + 0]);
				out.push_back(src[p + 3]);
			}
		}

		return true;
	}

	//BAKE A TILED uv0 PATTERN INTO THE STAMP'S uv1 SPACE.
	//
	//A kn5 vertex carries ONE uv set. BeamNG's exporter does not have that limit - its grille
	//material names a diffuse sampled with UV0 and an opacity map sampled with UV1, together -
	//so where it keeps both, this exporter has always had to choose, and choosing the pattern
	//silently dropped the cut that removes a grille where a headlight sits.
	//
	//The bake goes INTO uv1 because uv0 tiles: Automation's uvs repeat 60 to 130 times per
	//metre, so a cut baked into uv0 space would appear once per tile. uv1 is an atlas - one
	//place per triangle - which is the only space the two can be combined in.
	//
	//Triangles are rasterised in cropped-uv1 space, uv0 is interpolated across each, and the
	//diffuse is sampled there with wrapping. Alpha comes from the stamp at the same uv1
	//position, so pattern and cut land in register by construction.
	//HOW MUCH WORLD ONE UNIT OF U COVERS AGAINST ONE UNIT OF V, on the typical triangle.
	//
	//The bake writes into the stamp's uv space, and the SIZE of that image was being chosen from
	//how many times the pattern repeats along each uv axis - a measure of DETAIL. Nothing looked
	//at the shape of the patch in the world, so a strip that is half as tall as it is wide got a
	//square texture and its texels came out half as tall as they were wide.
	//
	//Measured on the GR3's carbon: the median triangle maps uv to world at 1.47 to 1, the 90th
	//percentile at 1.88, and 46% of triangles are worse than 1.5. The weave itself is drawn
	//correctly - the bake interpolates uv0 per texel, so its SHAPE is right - but the texels it
	//is drawn with are not square in the world, so it is sharp across one axis and smeared along
	//the other. On a weave already down to about eight texels a period that reads as squashed.
	//
	//The median, not the mean: a handful of degenerate slivers at 20 to 1 would otherwise drag
	//the whole texture into a shape nothing on the panel wants.
	float StampSpaceAspect(const AuExpKn5::Model& model, int material)
	{
		std::vector<float> ratios;

		for (size_t pi = 0; pi < model.parts.size(); pi++)
		{
			const AuExpKn5::MeshPart& part = model.parts[pi];

			if (part.material != material || part.indices.size() < 3)
			{
				continue;
			}

			for (size_t t = 0; t + 2 < part.indices.size(); t += 3)
			{
				const AuExpKn5::Vertex& a = part.vertices[part.indices[t]];
				const AuExpKn5::Vertex& b = part.vertices[part.indices[t + 1]];
				const AuExpKn5::Vertex& c = part.vertices[part.indices[t + 2]];

				//**u1/v1, THE STAMP UV, NOT u/v.** The bake writes into the stamp's space, so the
				//stamp's uv is the one whose shape decides the texel shape. Reading `u`/`v` here
				//measured uv0 instead - 1.10 to 1 on this car against uv1's 1.48 - so the
				//correction never fired and the first attempt at this changed nothing at all.
				const float du1 = b.u1 - a.u1, dv1 = b.v1 - a.v1;
				const float du2 = c.u1 - a.u1, dv2 = c.v1 - a.v1;
				const float det = du1 * dv2 - du2 * dv1;

				if (det > -1e-12f && det < 1e-12f)
				{
					continue;
				}

				//World vectors per unit u and per unit v, from the two edges
				float su[3], sv[3];

				const float e1[3] = { b.px - a.px, b.py - a.py, b.pz - a.pz };
				const float e2[3] = { c.px - a.px, c.py - a.py, c.pz - a.pz };

				for (int k = 0; k < 3; k++)
				{
					su[k] = (e1[k] * dv2 - e2[k] * dv1) / det;
					sv[k] = (e2[k] * du1 - e1[k] * du2) / det;
				}

				const float lu = sqrtf(su[0] * su[0] + su[1] * su[1] + su[2] * su[2]);
				const float lv = sqrtf(sv[0] * sv[0] + sv[1] * sv[1] + sv[2] * sv[2]);

				if (lu > 1e-9f && lv > 1e-9f)
				{
					ratios.push_back(lu / lv);
				}
			}
		}

		if (ratios.empty())
		{
			return 1.0f;
		}

		std::sort(ratios.begin(), ratios.end());

		return ratios[ratios.size() / 2];
	}


	//HOW MANY TEXELS A BAKE INTO STAMP SPACE NEEDS, from the repeats the material carries.
	//
	//Each axis gets the source resolution times the number of times the pattern repeats along it,
	//rounded up to a power of two between 512 and the ceiling. A wide thin grille comes out wide
	//and thin, which spends the memory where the detail is.
	//
	//Shared by the diffuse bake and the normal-map one so a material's two textures cannot be
	//baked at sizes that disagree.
	//Is every mesh wearing this material part of the interior? Named rather than flagged, the
	//same test the COCKPIT_HR node and the shading classes already use.
	bool MaterialIsInterior(const AuExpKn5::Model& model, int material)
	{
		bool any = false;

		for (size_t p = 0; p < model.parts.size(); p++)
		{
			if (model.parts[p].material != material)
			{
				continue;
			}

			if (model.parts[p].name.find("INTERIOR") == std::string::npos)
			{
				return false;
			}

			any = true;
		}

		return any;
	}


	void StampBakeSize(const AuExpKn5::Model& model, int material,
		unsigned int srcW, unsigned int srcH, unsigned int ceiling,
		unsigned int& bakeW, unsigned int& bakeH)
	{
		float repU = 1.0f, repV = 1.0f;

		{
			float lo0 = 0, hi0 = 0, lo1 = 0, hi1 = 0;
			bool seen = false;

			for (size_t pi = 0; pi < model.parts.size(); pi++)
			{
				if (model.parts[pi].material != material) continue;

				const std::vector<AuExpKn5::Vertex>& vs = model.parts[pi].vertices;

				for (size_t vi = 0; vi < vs.size(); vi++)
				{
					if (!seen)
					{
						lo0 = hi0 = vs[vi].u;
						lo1 = hi1 = vs[vi].v;
						seen = true;
						continue;
					}

					if (vs[vi].u < lo0) lo0 = vs[vi].u;
					if (vs[vi].u > hi0) hi0 = vs[vi].u;
					if (vs[vi].v < lo1) lo1 = vs[vi].v;
					if (vs[vi].v > hi1) hi1 = vs[vi].v;
				}
			}

			if (seen)
			{
				repU = hi0 - lo0;
				repV = hi1 - lo1;
			}
		}

		bakeW = 512;
		bakeH = 512;

		while (bakeW < ceiling && (float)bakeW < (float)srcW * repU) bakeW *= 2;
		while (bakeH < ceiling && (float)bakeH < (float)srcH * repV) bakeH *= 2;
	}


	bool BakeIntoStampSpace(const AuExpKn5::Model& model, int material,
		const std::vector<unsigned char>& diffuse, unsigned int dw, unsigned int dh,
		const std::vector<unsigned char>& mask, unsigned int mw, unsigned int mh,
		float cropU0, float cropV0, float cropU1, float cropV1,
		std::vector<unsigned char>& out, unsigned int ow, unsigned int oh)
	{
		if (diffuse.empty() || dw == 0 || dh == 0 || mask.empty() || mw == 0 || mh == 0)
		{
			return false;
		}

		const float spanU = (cropU1 - cropU0) > 1e-9f ? (cropU1 - cropU0) : 1.0f;
		const float spanV = (cropV1 - cropV0) > 1e-9f ? (cropV1 - cropV0) : 1.0f;

		//Alpha 0 where no triangle lands, so anything outside the material's own islands is
		//cut away rather than left as whatever colour happened to be in the buffer
		out.assign((size_t)ow * oh * 4, 0);

		bool any = false;

		for (size_t pi = 0; pi < model.parts.size(); pi++)
		{
			const AuExpKn5::MeshPart& part = model.parts[pi];

			if (part.material != material || part.indices.size() < 3)
			{
				continue;
			}

			for (size_t tri = 0; tri + 2 < part.indices.size(); tri += 3)
			{
				const AuExpKn5::Vertex* v[3] =
				{
					&part.vertices[part.indices[tri + 0]],
					&part.vertices[part.indices[tri + 1]],
					&part.vertices[part.indices[tri + 2]]
				};

				//Corners in output pixels, from the SAME remap the writer emits
				float px[3], py[3];

				for (int k = 0; k < 3; k++)
				{
					px[k] = ((v[k]->u1 - cropU0) / spanU) * (float)ow;
					py[k] = ((v[k]->v1 - cropV0) / spanV) * (float)oh;
				}

				const float area = (px[1] - px[0]) * (py[2] - py[0])
					- (px[2] - px[0]) * (py[1] - py[0]);

				if (area > -1e-6f && area < 1e-6f)
				{
					continue;
				}

				int minX = (int)floorf(px[0] < px[1] ? (px[0] < px[2] ? px[0] : px[2])
					: (px[1] < px[2] ? px[1] : px[2]));
				int maxX = (int)ceilf(px[0] > px[1] ? (px[0] > px[2] ? px[0] : px[2])
					: (px[1] > px[2] ? px[1] : px[2]));
				int minY = (int)floorf(py[0] < py[1] ? (py[0] < py[2] ? py[0] : py[2])
					: (py[1] < py[2] ? py[1] : py[2]));
				int maxY = (int)ceilf(py[0] > py[1] ? (py[0] > py[2] ? py[0] : py[2])
					: (py[1] > py[2] ? py[1] : py[2]));

				if (minX < 0) minX = 0;
				if (minY < 0) minY = 0;
				if (maxX > (int)ow) maxX = (int)ow;
				if (maxY > (int)oh) maxY = (int)oh;

				for (int y = minY; y < maxY; y++)
				{
					for (int x = minX; x < maxX; x++)
					{
						const float sx = (float)x + 0.5f;
						const float sy = (float)y + 0.5f;

						//Barycentric, so uv0 can be interpolated across the triangle
						float w0 = ((px[1] - sx) * (py[2] - sy) - (px[2] - sx) * (py[1] - sy)) / area;
						float w1 = ((px[2] - sx) * (py[0] - sy) - (px[0] - sx) * (py[2] - sy)) / area;
						float w2 = 1.0f - w0 - w1;

						//A small bleed, so neighbouring triangles do not leave seams
						const float edge = -0.002f;

						if (w0 < edge || w1 < edge || w2 < edge)
						{
							continue;
						}

						const float u = w0 * v[0]->u + w1 * v[1]->u + w2 * v[2]->u;
						const float vv = w0 * v[0]->v + w1 * v[1]->v + w2 * v[2]->v;

						//SUPERSAMPLED OVER THE TEXEL'S OWN FOOTPRINT, NOT ONE TAP AT ITS CENTRE.
						//
						//One nearest-neighbour sample per output texel is only right while a texel
						//covers at most one source pixel. A grille breaks that: the Beret's bakes to
						//2048 across a pattern repeating around 45 times, so each output texel spans
						//more than one of the pattern's 64 pixels and a one-pixel bar is kept or
						//skipped depending on where the centre happens to land. That is the grille
						//that came out as irregular, doubled and missing bars - reported as "low
						//resolution", when the texture already had the pixels.
						//
						//uv0 is affine across a triangle, so the texel's footprint in the pattern is
						//exact: the barycentric gradients give du and dv per output texel. The count
						//adapts to that footprint - a texel covering under one source pixel takes a
						//single tap, exactly as before, so a bake that was already sharp (the carbon
						//weave, sized for square texels) comes out unchanged. Capped at 8 per axis.
						const float dw0dx = (py[1] - py[2]) / area, dw0dy = (px[2] - px[1]) / area;
						const float dw1dx = (py[2] - py[0]) / area, dw1dy = (px[0] - px[2]) / area;

						const float du0 = v[0]->u - v[2]->u, du1 = v[1]->u - v[2]->u;
						const float dv0 = v[0]->v - v[2]->v, dv1 = v[1]->v - v[2]->v;

						const float dudx = dw0dx * du0 + dw1dx * du1, dudy = dw0dy * du0 + dw1dy * du1;
						const float dvdx = dw0dx * dv0 + dw1dx * dv1, dvdy = dw0dy * dv0 + dw1dy * dv1;

						const float spanX = (fabsf(dudx) + fabsf(dudy)) * (float)dw;
						const float spanY = (fabsf(dvdx) + fabsf(dvdy)) * (float)dh;

						int taps = (int)ceilf(spanX > spanY ? spanX : spanY);

						if (taps < 1) taps = 1;
						if (taps > 8) taps = 8;

						unsigned int sumR = 0, sumG = 0, sumB = 0;

						for (int j = 0; j < taps; j++)
						{
							const float oy = ((float)j + 0.5f) / (float)taps - 0.5f;

							for (int k = 0; k < taps; k++)
							{
								const float ox = ((float)k + 0.5f) / (float)taps - 0.5f;

								const float su = u + dudx * ox + dudy * oy;
								const float sv = vv + dvdx * ox + dvdy * oy;

								//WRAPPED, because this is the tiling set
								const float fu = su - floorf(su);
								const float fv = sv - floorf(sv);

								unsigned int tx = (unsigned int)(fu * (float)dw);
								unsigned int ty = (unsigned int)(fv * (float)dh);

								if (tx >= dw) tx = dw - 1;
								if (ty >= dh) ty = dh - 1;

								const size_t src = ((size_t)ty * dw + tx) * 4;

								sumR += diffuse[src + 0];
								sumG += diffuse[src + 1];
								sumB += diffuse[src + 2];
							}
						}

						const unsigned int n = (unsigned int)(taps * taps);
						const size_t dst = ((size_t)y * ow + x) * 4;

						out[dst + 0] = (unsigned char)((sumR + n / 2) / n);
						out[dst + 1] = (unsigned char)((sumG + n / 2) / n);
						out[dst + 2] = (unsigned char)((sumB + n / 2) / n);

						//And the cut, from the stamp at this same uv1 position
						unsigned int mx = (unsigned int)((unsigned long long)x * mw / ow);
						unsigned int my = (unsigned int)((unsigned long long)y * mh / oh);

						if (mx >= mw) mx = mw - 1;
						if (my >= mh) my = mh - 1;

						out[dst + 3] = mask[(size_t)my * mw + mx];

						any = true;
					}
				}
			}
		}

		return any;
	}


	bool BuildDdsUncompressed(std::vector<unsigned char>& out,
		const std::vector<unsigned char>& rgba, unsigned int width, unsigned int height)
	{
		if (width == 0 || height == 0 || rgba.size() < (size_t)width * height * 4)
		{
			return false;
		}

		out.clear();
		out.reserve(128 + (size_t)width * height * 4);

		BuildDdsHeader(out, width, height, nullptr, width * 4);

		for (size_t p = 0; p < (size_t)width * height; p++)
		{
			out.push_back(rgba[p * 4 + 2]);   //B
			out.push_back(rgba[p * 4 + 1]);   //G
			out.push_back(rgba[p * 4 + 0]);   //R
			out.push_back(rgba[p * 4 + 3]);   //A
		}

		return true;
	}


	//Halves a cutout mask for as long as the holes still land where they did.
	//
	//These masks are the whole of the model's size: a stamp layer is 4096 square and, at
	//DXT5's byte a texel, sixteen megabytes each. Eight materials on one car covered the
	//whole stamp in their second uv set, so cropping could not touch them, and the file
	//came to 167 MB against 36-44 MB for a stock Kunos car.
	//
	//Shrinking is safe here in a way it would not be for a real texture, because this path
	//only ever handles a FLAT colour plus a binary mask - there is no image detail in the
	//colour to lose, only hole edges. So the measure is simply how many texels change their
	//answer, counted against the ORIGINAL rather than the previous level so the error
	//cannot creep, and expressed as a fraction of the hole area rather than of the whole
	//texture, which would let a mask with few holes shrink to nothing.
	//
	//At two percent this took the eight big masks from 16 MB each to 4 MB, and the model
	//from 167 MB to roughly 45.
	void ShrinkMask(std::vector<unsigned char>& mask, unsigned int& width, unsigned int& height,
		float tolerance, unsigned int floorSize)
	{
		if (mask.size() < (size_t)width * height || width == 0 || height == 0)
		{
			return;
		}

		size_t cut = 0;

		for (size_t i = 0; i < (size_t)width * height; i++)
		{
			if (mask[i] < 128) cut++;
		}

		//Nothing to preserve, and nothing to gain: an all-opaque mask should not have got here
		if (cut == 0)
		{
			return;
		}

		const std::vector<unsigned char> original = mask;
		const unsigned int origW = width, origH = height;

		while (width > floorSize && height > floorSize && (width % 2) == 0 && (height % 2) == 0)
		{
			const unsigned int nw = width / 2, nh = height / 2;

			std::vector<unsigned char> half((size_t)nw * nh, 255);

			for (unsigned int y = 0; y < nh; y++)
			{
				for (unsigned int x = 0; x < nw; x++)
				{
					//Majority of the four: a hole survives when it covers half the texel.
					//Named 'half' rather than 'small' - Windows' rpcndr.h defines small as char.
					int holes = 0;

					if (mask[(size_t)(y * 2) * width + x * 2] < 128) holes++;
					if (mask[(size_t)(y * 2) * width + x * 2 + 1] < 128) holes++;
					if (mask[(size_t)(y * 2 + 1) * width + x * 2] < 128) holes++;
					if (mask[(size_t)(y * 2 + 1) * width + x * 2 + 1] < 128) holes++;

					half[(size_t)y * nw + x] = holes >= 2 ? 0 : 255;
				}
			}

			//How many texels of the ORIGINAL would now get the wrong answer
			size_t wrong = 0;

			for (unsigned int y = 0; y < origH; y++)
			{
				const unsigned int sy = (unsigned int)((size_t)y * nh / origH);

				for (unsigned int x = 0; x < origW; x++)
				{
					const unsigned int sx = (unsigned int)((size_t)x * nw / origW);

					const bool wasCut = original[(size_t)y * origW + x] < 128;
					const bool nowCut = half[(size_t)(sy < nh ? sy : nh - 1) * nw + (sx < nw ? sx : nw - 1)] < 128;

					if (wasCut != nowCut) wrong++;
				}
			}

			if ((float)wrong > tolerance * (float)cut)
			{
				break;
			}

			mask.swap(half);
			width = nw;
			height = nh;
		}
	}


	//What KIND of surface is this? One decision, made once.
	//
	//Used when building textures and again when writing the material. It started as two
	//copies of the same reasoning in two places, which is exactly the sort of thing that
	//drifts apart silently, so it lives here now.
	//
	//Classifying by material NAME is safe in a way it is not for fixtures: these names come
	//out of Automation's own material library, so MI_CarbonFiber really is carbon whatever
	//shape someone used it on.
	//IS THIS MATERIAL A LAMP? By Automation's own library names, which this exporter already
	//trusts in two other places - keeping lamp meshes out of the merge, and naming meshes in
	//lights.ini - for the reason recorded there: a modder can press any fixture into service as
	//a tail light, but whatever they use they picked a LIGHT MATERIAL for it. BeamNG's exporter
	//keys its light animations off the same names.
	bool IsLampMaterial(const std::string& n)
	{
		return n.find("Headlight") != std::string::npos
			|| n.find("Brakelight") != std::string::npos
			|| n.find("Reversinglight") != std::string::npos
			|| n.find("Indicatorlight") != std::string::npos;
	}


	//IS THIS ONE OF THE DASH'S WARNING LAMPS? Automation names them all `Gauge_<meaning>`,
	//which is the same name WriteTellTales matches on to wire each one to the car's state.
	//
	//They need answering HERE as well, because of what they arrive as: the material tint is
	//white and the "texture" is a 2x2 pure black map - the icon is drawn by the mod on
	//BeamNG's side, and the black is what BeamNG's own emissive channel lights up. AC has no
	//such channel. ksEmissive is a MULTIPLIER OF THE DIFFUSE on every shader that has it, so
	//a lamp whose diffuse is black stays black however hard the script drives it, which is
	//exactly what was reported: eleven black boxes on a dash, the script running perfectly.
	bool IsTellTaleMaterial(const std::string& n)
	{
		return n.size() > 6 && n.compare(0, 6, "Gauge_") == 0;
	}


	//IS THIS AUTOMATION'S CARBON PAINT? Not a carbon MATERIAL - MI_CarbonFiber, with its weave in
	//a clear coat normal map - but the paint of that name, which a builder can put on any panel.
	//It arrives as a material called `M_AramidFibre` (and numbered copies of it), carrying the
	//paint's fibre colour as its tint and its base colour as the second tint, and no picture: the
	//weave in Automation is projected in world space by the paint shader, so nothing comes over
	//but the colours. On a tester's Z-Performance it covered twenty square metres of the car -
	//diffuser, lip, vents, wing - and every metre of it came out flat grey.
	bool IsFibrePaint(const AuExpKn5::Material& m)
	{
		std::string lower = m.name;

		for (size_t i = 0; i < lower.size(); i++)
		{
			lower[i] = (char)tolower((unsigned char)lower[i]);
		}

		//NOT ON A STAMPED PANEL - see ShadeClassOf, which makes that carbon instead
		return m.diffuseTexture == nullptr && !m.stamped
			&& (lower.find("aramidfibre") != std::string::npos
				|| lower.find("carbonfibre") != std::string::npos);
	}


	//A carbon PAINT on a panel the stamp cuts. See ShadeClassOf.
	bool IsStampedFibrePaint(const AuExpKn5::Material& m)
	{
		if (!m.stamped || m.diffuseTexture != nullptr)
		{
			return false;
		}

		std::string lower = m.name;

		for (size_t i = 0; i < lower.size(); i++)
		{
			lower[i] = (char)tolower((unsigned char)lower[i]);
		}

		return lower.find("aramidfibre") != std::string::npos
			|| lower.find("carbonfibre") != std::string::npos;
	}


	const char* ShadeClassOf(const AuExpKn5::Material& m)
	{
		if (m.transparent)
		{
			return "glass";
		}

		const std::string& mn = m.name;

		//CARBON FIBRE IS THE WEAVE, NOT THE WORD.
		//
		//Reported 2026-09-08: carbon CERAMIC BRAKES were coming out with the carbon fibre
		//weave drawn into them. A carbon ceramic rotor is a smooth grey ceramic and has no
		//weave at all; the only thing it shares with a body panel is four letters of its name.
		//
		//Matching the name alone claimed `MI_BrakeRotor_Carbon` and its `_disc` clone, and
		//"carbon" is what turns on the drawn twill in the diffuse - so the disc got a woven
		//pattern painted onto it.
		//
		//MEASURED OVER ALL 33 EXPORTED CARS, and the separation is total:
		//
		//    MI_CarbonFiber / _2 / _CP      27 materials   ALL carry a ccNM
		//    MI_BrakeRotor_Carbon / _disc   25 materials   NONE carries one
		//
		//The weave lives in the clear coat's bottom normal map and nothing else on a car has
		//one - that is already recorded where `weaveTexture` is read, and it is the same fact
		//that lets the twill be drawn at all. So requiring it here is not a new rule, it is
		//the existing one asked in the right place. Anything named Carbon WITHOUT a weave is
		//something else wearing the word, exactly as the paint test says of "paint".
		//
		//This can only ever REMOVE a carbon classification, so nothing that renders correctly
		//today can start rendering as carbon because of it.
		if (mn.find("Carbon") != std::string::npos && m.weaveTexture != nullptr)
		{
			return "carbon";
		}

		//A CARBON PAINT THE STAMP CUTS IS CARBON, NOT PAINT.
		//
		//A carbon paint (a workshop `M_AramidFibre`, no picture of its own) keeps its weave in
		//the paint shader's detail map, tiled over whatever uv the mesh carries. On a panel the
		//stamp cuts, that uv is the STAMP's - a flat projection across the whole car - so on any
		//face running along the projection the weave smears into streaks, and the tiling needed
		//to hit 87.5 repeats a metre came out at x672 to x2148. Reported 2026-12-01 on a
		//player's car as streaked pillars and wheel arches.
		//
		//Automation's own carbon never had this: it is drawn as a twill and BAKED into the
		//stamp's space, sampled through the panel's own uv0 (section 2b), so the cut and an
		//unsmeared weave live in one texture. The same route serves the carbon paint. Panels
		//with no stamp keep the carbon-paint route, which looks right as it is.
		if (IsStampedFibrePaint(m))
		{
			return "carbon";
		}

		const bool isMetal =
			mn.find("Metal") != std::string::npos || mn.find("metal") != std::string::npos
			|| mn.find("Chrome") != std::string::npos || mn.find("Alumin") != std::string::npos
			|| mn.find("Steel") != std::string::npos || mn.find("Iron") != std::string::npos
			|| mn.find("Bolt") != std::string::npos || mn.find("Alloy") != std::string::npos
			|| mn.find("Exhaust") != std::string::npos;

		//AUTOMATION DOES NOT CALL EVERY PAINT A PAINT, so the SDK's answer is not enough on
		//its own. A shared car's whole body arrived as `CS_SimplePaint_Inst` with IsPaint()
		//FALSE, fell through to the default shader, and rendered as matte black. People use
		//their own paint materials and this exporter has to cope with names it has not seen.
		//
		//Two faults, and the first is plain: the old test was `find("Carpaint")`, CASE
		//SENSITIVE, so a material actually called **CarPaint** did not match it either.
		std::string lower = mn;

		for (size_t i = 0; i < lower.size(); i++)
		{
			lower[i] = (char)tolower((unsigned char)lower[i]);
		}

		//THREE GUARDS, EACH EARNING ITS PLACE AGAINST THE EXPORTED FLEET:
		//
		//  - "unpaint" is excluded, because `MI_Metal_UnpaintedAlloyRocker` contains "paint"
		//    while being the exact opposite of painted.
		//  - a material the metal test already claims keeps metal. `M_PaintedSteel_*` (7 of
		//    them) and `MI_Aluminium_Car_Paint` are painted things, not car paint, and they
		//    look right today as metal.
		//  - it must have NO DIFFUSE MAP of its own. Car paint in Automation is a flat tint;
		//    anything carrying its own picture is something else wearing the word, and this
		//    is what keeps `CarPaint_Grille_000` (a grille texture) and the two
		//    `M_Custom_Image_Paint` artwork materials out.
		//
		//Measured over every exported car, that promotes exactly `CS_SimplePaint_Inst`,
		//`CarPaint`, `Paint_Misc_*` and `MI_SuspensionPaint*` - and moves nothing else.
		const bool namedPaint = lower.find("paint") != std::string::npos
			&& lower.find("unpaint") == std::string::npos
			&& !isMetal
			&& m.diffuseTexture == nullptr;

		//THE NO-DIFFUSE GUARD HAS TO COVER EVERY ROUTE IN, NOT JUST THE LAST ONE.
		//
		//It was written for `namedPaint` alone, and the comment above says it keeps
		//`CarPaint_Grille_000` out. It did not: the case-insensitive "carpaint" clause beside it
		//matches that name first and returned "paint" before the guard was ever consulted. So a
		//grille went out on ksPerPixelMultiMap_AT - which alpha tests against txNormal - while its
		//headlight cut was baked into the DIFFUSE alpha (see BakeIntoStampSpace). The cut was
		//there and nothing read it, and the grille ran straight across both headlights on the
		//Beret, undoing the 2026-08-28 fix without touching a line of it.
		//
		//Measured over every exported car, CarPaint_Grille_000 is the ONLY paint-classed material
		//that carries its own diffuse map, so guarding all four routes moves exactly that and
		//nothing else. Car paint in Automation is a flat tint; a picture means something else.
		//A CARBON PAINT IS PAINT. It is clear coated - the tester's reads roughness 0.15,
		//metallicity 0.69 - so paint's gloss and fresnel are the right response, and the paint
		//path is the one that carries a tiled detail map, which is where its weave goes.
		if (IsFibrePaint(m))
		{
			return "paint";
		}

		if ((m.isPaint || m.isBodyPaint
			|| lower.find("carpaint") != std::string::npos
			|| lower.find("paint_") != std::string::npos
			|| namedPaint)
			&& m.diffuseTexture == nullptr)
		{
			return "paint";
		}

		if (isMetal)
		{
			if (mn.find("Chrome") != std::string::npos)
			{
				return "chrome";
			}

			//Metal is three surfaces, not one. Rims are bright with a soft highlight,
			//chrome is a dark base with a hard one - which is what chrome IS - and engine
			//bay metal sits between. Averaging them made all three wrong.
			//BRUSHED AND POLISHED ARE THEIR OWN SURFACE, not a bright rim. Lumping them in
			//with rims left brushed steel dark and satin-looking - see ShadeValuesFor, where
			//the three metal classes are now three measured rows rather than one averaged.
			if (AuExpKn5::IsBrushedFinish(mn))
			{
				return "brushedmetal";
			}

			if (mn.find("Alumin") != std::string::npos || mn.find("Alloy") != std::string::npos
				|| mn.find("Rim") != std::string::npos || mn.find("Wheel") != std::string::npos)
			{
				return "brightmetal";
			}

			return "metal";
		}

		//THE CABIN'S OWN THREE SURFACES - see BuildCabinGrain for why they are split out.
		//
		//Only a material that is a TINT and nothing else: one carrying its own picture keeps
		//the path it had, since its alpha means something of its own and would mask the grain
		//out. Tyres are rubber but have their own shader, and a warning lamp is plastic-named
		//on no car but is kept out on principle - its swatch is not its colour.
		if (m.diffuseTexture == nullptr && !m.tyre && !m.brakeDisc && !IsTellTaleMaterial(mn)
			&& lower.find("tyre") == std::string::npos && lower.find("tire") == std::string::npos)
		{
			if (lower.find("alcantara") != std::string::npos || lower.find("suede") != std::string::npos
				|| lower.find("fabric") != std::string::npos || lower.find("cloth") != std::string::npos
				|| lower.find("carpet") != std::string::npos || lower.find("felt") != std::string::npos)
			{
				return "fabric";
			}

			if (lower.find("leather") != std::string::npos || lower.find("vinyl") != std::string::npos)
			{
				return "leather";
			}

			if (lower.find("plastic") != std::string::npos || lower.find("rubber") != std::string::npos
				|| lower.find("matte") != std::string::npos)
			{
				return "plastic";
			}
		}

		if (mn.find("Rubber") != std::string::npos || mn.find("Matte") != std::string::npos
			|| mn.find("Alcantara") != std::string::npos || mn.find("Vinyl") != std::string::npos
			|| mn.find("Plastic") != std::string::npos)
		{
			return "matte";
		}

		return "default";
	}


	//Which surfaces want a MultiMap shader, and therefore fresnel.
	//
	//ksPerPixelAT has six properties and no fresnel whatsoever, so anything on it has no
	//glancing-angle reflection at all. That is fine for cloth and plastic and quietly wrong
	//for everything shiny: it is why metal read as grey paint. Kunos put metal on
	//ksPerPixelMultiMap 83 times across 25 cars, chrome 30 times and carbon 36; they use
	//ksPerPixelAT for these almost never.
	//Which paint-shop group a material belongs to, or 0 for none.
	//
	//1 is paint, 2 is the metal family. They are kept apart from each other and from
	//everything else because Content Manager REWRITES the texture an entry names, so anything
	//sharing it is rewritten too - and a material that alpha tests against that texture ends
	//up with holes in it. Carbon is left out on purpose: its weave is a real diffuse map, and
	//an entry would paint over it.
	int ShopClassOf(const AuExpKn5::Material& m)
	{
		const char* c = ShadeClassOf(m);

		if (strcmp(c, "paint") == 0)
		{
			return 1;
		}

		if (AuExpKn5::IsMetalClass(c))
		{
			return 2;
		}

		return 0;
	}

	//Which cabin grain a material takes: 0 none, 1 plastic, 2 fabric, 3 leather
	int CabinGrainOf(const AuExpKn5::Material& m)
	{
		const char* c = ShadeClassOf(m);

		return strcmp(c, "plastic") == 0 ? 1 : (strcmp(c, "fabric") == 0 ? 2
			: (strcmp(c, "leather") == 0 ? 3 : 0));
	}

	const char* const CABIN_GRAIN_NAMES[4] = { "", "cabin_plastic.dds", "cabin_fabric.dds",
		"cabin_leather.dds" };

	//How many times a metre each grain repeats. Kunos tile theirs at a median of 80, 45 and 35
	//on cabin uvs - plastic finest, leather coarsest - and these keep that order at a scale
	//where the grain reads at arm's length: a 256 texel plastic tile over 3.6 cm, fabric over
	//6 cm, and leather over 8 cm, which puts its pebbles about 3 mm apart.
	const float CABIN_GRAIN_REPEAT[4] = { 0.0f, 28.0f, 16.0f, 12.0f };

	//THE CABIN IS ON MULTIMAP TOO NOW, because that is the shader with a detail slot - and a
	//fresnel term, however small Kunos keep it indoors.
	bool UsesMultiMap(const AuExpKn5::Material& m)
	{
		const char* c = ShadeClassOf(m);

		return strcmp(c, "paint") == 0 || strcmp(c, "carbon") == 0 || AuExpKn5::IsMetalClass(c)
			|| CabinGrainOf(m) != 0;
	}


	//==== SURFACE FROM AUTOMATION - BEGIN (compiled on its own by tools/test_surface.py) ====
	//
	//AUTOMATION SAYS HOW ROUGH EACH SURFACE IS, and the cabin was being shaded by its name.
	//Found 2026-10-28: the SDK's roughness scalar is BeamNG's roughnessFactor, material for
	//material, and it separates what the name classes cannot - textured carpet and suede at 1.0
	//were falling to the glossy default row, vinyl (0.55) and leather (0.85) shared one row.
	//
	//THE EXPONENT IS 16 / ROUGHNESS, because that one curve already runs through the Kunos medians
	//the class rows were measured from, at the roughness Automation gives each class:
	//
	//    steel    0.20 ->  80   (Kunos metal 80)
	//    plastic  0.40 ->  40   (Kunos plastic 40)
	//    leather  0.85 ->  19   (Kunos leather 20)
	//    fabric   1.00 ->  16   (Kunos fabric 15)
	//
	//so a plastic stays where it was, and everything Automation describes differently moves by
	//exactly as much as Automation says it differs.
	float SurfaceExponent(float roughness)
	{
		const float r = roughness < 0.04f ? 0.04f : (roughness > 1.0f ? 1.0f : roughness);
		const float e = 16.0f / r;

		return e < 8.0f ? 8.0f : (e > 400.0f ? 400.0f : e);
	}

	//AND A NON-METAL'S SPECULAR FALLS AS IT ROUGHENS, through the same medians: the default row's
	//0.30 for anything glossier than 0.1, plastic 0.20 at 0.4, leather 0.15 at 0.85, fabric 0.08
	//at 1.0. A metal keeps its class's specular; only its exponent follows the roughness.
	float DielectricSpecular(float roughness)
	{
		static const float at[4] = { 0.10f, 0.40f, 0.85f, 1.00f };
		static const float spec[4] = { 0.30f, 0.20f, 0.15f, 0.08f };

		if (roughness <= at[0])
		{
			return spec[0];
		}

		for (int k = 1; k < 4; k++)
		{
			if (roughness <= at[k])
			{
				const float t = (roughness - at[k - 1]) / (at[k] - at[k - 1]);
				return spec[k - 1] + (spec[k] - spec[k - 1]) * t;
			}
		}

		return spec[3];
	}

	//WHETHER AUTOMATION ACTUALLY AUTHORED A ROUGHNESS. Three things it hands over are not one:
	//  - a textured slot, where the scalar multiplies a map nothing here reads (alcantara's is 2);
	//  - zero on a non-metal with no map - every warning lamp, bulb and the black rubber - which is
	//    a slot left at nothing, not a mirror; chrome's zero comes with metal 1 and is real;
	//  - all three slots at exactly 1, which is a material Automation never described at all.
	bool AuthoredRoughness(float rough, float metal, float spec, bool textured)
	{
		if (textured || !(rough >= 0.0f) || rough > 1.0f)
		{
			return false;
		}

		if (rough == 1.0f && metal == 1.0f && spec == 1.0f)
		{
			return false;
		}

		return !(rough <= 0.0f && metal < 0.99f);
	}

	//NORMAL MAP STRENGTH, as BeamNG applies normalMapStrength: the tilt shortened, the vector made
	//whole again. Pixels are RGBA with X, Y and Z in the first three, (n + 1) x 127.5.
	void ScaleNormalRelief(std::vector<unsigned char>& rgba, float strength)
	{
		for (size_t p = 0; p + 3 < rgba.size(); p += 4)
		{
			float x = (float)rgba[p] / 127.5f - 1.0f;
			float y = (float)rgba[p + 1] / 127.5f - 1.0f;
			float z = (float)rgba[p + 2] / 127.5f - 1.0f;

			x *= strength;
			y *= strength;
			z = z < 0.0f ? 0.0f : z;

			const float len = sqrtf(x * x + y * y + z * z);

			if (len < 1e-6f)
			{
				x = 0.0f; y = 0.0f; z = 1.0f;
			}
			else
			{
				x /= len; y /= len; z /= len;
			}

			const float v[3] = { x, y, z };

			for (int k = 0; k < 3; k++)
			{
				const float c = (v[k] + 1.0f) * 127.5f + 0.5f;
				rgba[p + k] = (unsigned char)(c < 0.0f ? 0.0f : (c > 255.0f ? 255.0f : c));
			}
		}
	}
	//WHICH BYTE OF A DECODED RGBA TEXEL A MAP'S VALUE IS IN. The SDK names the channel A, R, G or
	//B (0..3) - a packed roughness / metallic / occlusion map keeps each in its own. But its
	//default is A, and a single-channel map decodes with its value in R, G and B and an alpha of
	//255 throughout - read by the letter, every such map would say 1.0. So an alpha that holds
	//nothing but 255 hands over to R.
	int ChannelOffset(const std::vector<unsigned char>& rgba, int sdkChannel)
	{
		const int offset = sdkChannel == 1 ? 0 : (sdkChannel == 2 ? 1 : (sdkChannel == 3 ? 2 : 3));

		if (offset != 3)
		{
			return offset;
		}

		for (size_t p = 3; p < rgba.size(); p += 4)
		{
			if (rgba[p] != 255)
			{
				return 3;
			}
		}

		return 0;
	}

	//The map's average in that channel, 0..1 - what a whole surface's roughness or metalness is
	//when AC can only take one number for it
	float ChannelMean(const std::vector<unsigned char>& rgba, int sdkChannel)
	{
		const int offset = ChannelOffset(rgba, sdkChannel);
		double sum = 0.0;
		size_t n = 0;

		for (size_t p = (size_t)offset; p < rgba.size(); p += 4)
		{
			sum += rgba[p];
			n++;
		}

		return n ? (float)(sum / (double)n / 255.0) : 0.0f;
	}

	//AMBIENT OCCLUSION, BAKED INTO THE COLOUR AT THE AMBIENT LIGHT'S SHARE OF IT. Automation (Unreal)
	//applies occlusion to indirect light only; AC has no slot for it, and darkening the whole
	//colour would also shade the parts the sun reaches. AC lights a surface as ambient plus
	//diffuse, and the cabin rows carry the two at 0.34 and 0.36 - so occlusion at about half its
	//depth is what darkening only the ambient half amounts to. `strength` is that share times the
	//map's own multiplier. The map is sampled at the colour's resolution by position, as it was
	//authored on the same uvs.
	void BakeAmbientOcclusion(std::vector<unsigned char>& diffuse, unsigned int w, unsigned int h,
		const std::vector<unsigned char>& ao, unsigned int aw, unsigned int ah, int sdkChannel,
		float strength)
	{
		if (w == 0 || h == 0 || aw == 0 || ah == 0 || ao.size() < (size_t)aw * ah * 4)
		{
			return;
		}

		const int offset = ChannelOffset(ao, sdkChannel);
		const float k = strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength);

		for (unsigned int y = 0; y < h; y++)
		{
			const unsigned int ay = (unsigned int)(((unsigned long long)y * ah) / h);

			for (unsigned int x = 0; x < w; x++)
			{
				const unsigned int ax = (unsigned int)(((unsigned long long)x * aw) / w);
				const float occ = (float)ao[((size_t)ay * aw + ax) * 4 + offset] / 255.0f;
				const float f = 1.0f - k * (1.0f - occ);
				const size_t p = ((size_t)y * w + x) * 4;

				for (int c = 0; c < 3; c++)
				{
					diffuse[p + c] = (unsigned char)((float)diffuse[p + c] * f + 0.5f);
				}
			}
		}
	}
	//==== SURFACE FROM AUTOMATION - END ====

	//A paint's metallic, 0 to 1 - 0 when Automation handed none over. See paintExponent.
	float PaintMetalOf(const AuExpKn5::Material& mat)
	{
		const float metal = mat.autoMetal;
		return metal < 0.0f ? 0.0f : (metal > 1.0f ? 1.0f : metal);
	}



	//A roughness or metallic MAP's average, through the same decoder every other texture uses.
	//False where it cannot be read, and then the material is left to its class as before.
	bool MapMean(const AuCarExpTexture* texture, int sdkChannel, float& mean)
	{
		if (texture == nullptr)
		{
			return false;
		}

		std::vector<unsigned char> pixels;
		unsigned int w = 0, h = 0;

		if (!DecodeTexture(texture, pixels, w, h) || pixels.empty())
		{
			return false;
		}

		mean = ChannelMean(pixels, sdkChannel);
		return true;
	}


	//Ambient, diffuse, specular, exponent, fresnelC, fresnelEXP, fresnelMaxLevel.
	//Medians measured over the stock cars, per class.
	void ShadeValuesFor(const char* shadeClass, float out[7])
	{
		struct Row { const char* name; float v[7]; };

		static const Row table[] =
		{
			//SPECULAR AND EXPONENT MOVED TO THE EXTERIOR MEDIAN, 2026-09-11, on a report that
			//the weave was right but not shiny enough.
			//
			//Measured over 24 real carbon materials in the library, and **the distribution is
			//bimodal by where the carbon is**: interior trim sits around 0.30/0.30/0.30 exp 40,
			//exterior panels around 0.45/0.50/0.60 exp 60. Averaging the two gives a number
			//that is wrong for both. Automation's carbon is body panels, so the exterior half
			//is the one to match - and we were DIMMER than it on every term.
			//
			//Only specular and the exponent are moved. Ambient and diffuse would raise the
			//base brightness, and brightness is what was just fixed - see the mipmap note in
			//[[ac-multimap-txmaps]]. A lower exponent is a broader highlight, which is what
			//"shinier" means on a surface whose colour is nearly black.
			{ "carbon",      { 0.40f, 0.45f, 0.60f,  60.0f, 0.02f, 3.0f, 0.15f } },
			{ "paint",       { 0.45f, 0.50f, 1.00f,  50.0f, 0.05f, 3.5f, 0.60f } },
			//SPECULAR 5, NOT 0.52. Every chrome material in the stock cars is an order of
			//magnitude shinier than this row used to say - m3e30 INT_Cromato 5, m3e30
			//Chrome 12, 458 INT_Cromato 2, 458 MAT_Cromato 5 - and at half a unit chrome
			//renders as grey plastic, which is exactly how the GT3's rims came out. The
			//other six are close to the stock median already and only the exponent and
			//fresnel move with it.
			{ "chrome",      { 0.20f, 0.10f, 5.00f, 175.0f, 0.20f, 1.5f, 0.35f } },
			//THREE METAL ROWS, MEASURED, NOT ONE ROW AVERAGED FROM THREE SAMPLES.
			//
			//These used to be a single "bright" row picked off the 458's two metals and the
			//M3's rim. Three samples is not a measurement, and it landed brushed steel at
			//ambient 0.15 - darker than any of the three classes below - which is what made
			//it read as dark and rough in game.
			//
			//Re-measured across all 121 ks_* Kunos cars, taking every material on a MultiMap
			//shader whose name says what it is. Chrome is excluded; it has its own row above.
			//The medians separate cleanly, and they separate in a way that makes physical
			//sense - which is the reason for keeping three rows rather than splitting the
			//difference:
			//
			//    rim / alloy   n=40   amb 0.35  diff 0.35  spec 0.30  EXP 45
			//    brushed       n= 1   amb 0.60  diff 0.70  spec 1.00  EXP 20
			//    plain metal   n=39   amb 0.20  diff 0.20  spec 0.50  EXP 80
			//
			//Engine-bay metal is dark with a tight highlight, a rim is lighter with a softer
			//one, and brushed steel is bright with a broad sheen - a brushed finish scatters,
			//which is exactly what a low exponent and a high specular describe.
			//
			//THE BRUSHED ROW TAKES ITS LEVEL FROM THE POPULATION AND ITS CHARACTER FROM ONE
			//MATERIAL, because the one material turned out to be trustworthy about only one
			//of those two things.
			//
			//It was briefly ambient 0.60 and diffuse 0.70, copied wholesale from
			//ks_alfa_romeo_gta INT_metal_brushed - the only thing Kunos ship that is named as
			//brushed metal. In game that came out visibly too bright, and splitting the same
			//metals by where they sit says why: that material is an outlier against every
			//group including its own.
			//
			//                     n    ambient  diffuse  specular  EXP
			//    interior        29     0.25     0.20      0.60     75
			//    exterior        29     0.35     0.30      0.30     60
			//    INT_metal_brushed      0.60     0.70      1.00     20
			//
			//Two and a half times its own group's ambient and three times its diffuse. (The
			//first guess was that interior materials are authored bright to compensate for a
			//shadowed cabin - measured, they are the DARKER group, so that is not it either.
			//It is simply one unusual material.)
			//
			//So ambient and diffuse come from the exterior metals, which is where a wheel
			//actually lives, and the exemplar is kept only for what distinguishes a brushed
			//finish from a rim: specular 1.00 against 0.30 with the exponent down at 20
			//against 60 - a strong, BROAD highlight. That is a sheen rather than a pinpoint,
			//and it is the one thing about that material that is about being brushed rather
			//than about being that particular part.
			{ "brushedmetal", { 0.35f, 0.30f, 1.00f,  20.0f, 0.10f, 3.00f, 0.30f } },
			{ "brightmetal",  { 0.35f, 0.35f, 0.30f,  45.0f, 0.05f, 2.00f, 0.30f } },
			{ "metal",        { 0.20f, 0.20f, 0.50f,  80.0f, 0.06f, 1.65f, 0.20f } },
			{ "matte",       { 0.34f, 0.36f, 0.12f,  30.0f, 0.00f, 1.0f, 0.00f } },
			//THE CABIN'S THREE, off Kunos' own MultiMap cabin materials across the ks_* cars -
			//medians of 333 plastics, 121 fabrics and 124 leathers. Specular, exponent and the
			//fresnel are theirs; ambient and diffuse stay at the matte row's, which is what keeps
			//each colour the one Automation shows. (Kunos write 0.30 / 0.25, but against a diffuse
			//and a detail map authored to suit it.) Fabric is the dullest by far - specular 0.08,
			//exponent 15 - which is what a napped surface is.
			{ "plastic",     { 0.34f, 0.36f, 0.20f,  40.0f, 0.01f, 3.0f, 0.055f } },
			{ "fabric",      { 0.34f, 0.36f, 0.08f,  15.0f, 0.00f, 2.5f, 0.01f } },
			{ "leather",     { 0.34f, 0.36f, 0.15f,  20.0f, 0.01f, 4.0f, 0.03f } },
			{ "default",     { 0.34f, 0.33f, 0.30f,  58.0f, 0.00f, 1.0f, 0.00f } },
		};

		for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
		{
			if (strcmp(table[i].name, shadeClass) == 0)
			{
				for (int k = 0; k < 7; k++)
				{
					out[k] = table[i].v[k];
				}

				return;
			}
		}

		//The last row is the fallback. Indexed from the end rather than by a literal, which
		//was 6 and silently became the wrong row the moment a class was added above it.
		const Row& fallback = table[sizeof(table) / sizeof(table[0]) - 1];

		for (int k = 0; k < 7; k++)
		{
			out[k] = fallback.v[k];
		}
	}


	//Halves an RGBA image until neither side is over a cap. A plain box filter, which is
	//right for a normal map: averaging neighbouring normals is what a mip level is.
	//
	//Needed because a BC5 source cannot be passed through - AC does not read BC5 - so it has
	//to be decoded, and decoded means uncompressed at four bytes a texel. A 1024 square
	//normal map is then 4 MB, and there are a dozen of them on a car.
	void CapImage(std::vector<unsigned char>& rgba, unsigned int& width, unsigned int& height,
		unsigned int cap)
	{
		while ((width > cap || height > cap) && width >= 2 && height >= 2
			&& rgba.size() >= (size_t)width * height * 4)
		{
			const unsigned int nw = width / 2, nh = height / 2;

			//Named reduced, not small - rpcndr.h defines small as char and it does not survive
			std::vector<unsigned char> reduced((size_t)nw * nh * 4);

			for (unsigned int y = 0; y < nh; y++)
			{
				for (unsigned int x = 0; x < nw; x++)
				{
					for (int c = 0; c < 4; c++)
					{
						const size_t a = ((size_t)(y * 2) * width + x * 2) * 4 + c;
						const size_t b = ((size_t)(y * 2) * width + x * 2 + 1) * 4 + c;
						const size_t d = ((size_t)(y * 2 + 1) * width + x * 2) * 4 + c;
						const size_t e = ((size_t)(y * 2 + 1) * width + x * 2 + 1) * 4 + c;

						reduced[((size_t)y * nw + x) * 4 + c] =
							(unsigned char)(((int)rgba[a] + rgba[b] + rgba[d] + rgba[e]) / 4);
					}
				}
			}

			rgba.swap(reduced);
			width = nw;
			height = nh;
		}
	}


	//A flat colour with a real cutout, as DXT5.
	//
	//This is DXT1's replacement, and the reason is measured rather than assumed: across
	//sixty Kunos cars there are 554 DXT1 textures and not one of the seventeen alpha
	//tested materials using DXT1 has a single genuine hole in it. Every real cutout Kunos
	//ships is DXT5, DXT3, PNG or uncompressed. AC does not honour DXT1's one-bit
	//punch-through alpha in the colour pass - which is why the lettering, written
	//uncompressed with a true alpha channel, cut correctly in game while these did not,
	//and why the showroom disagreed: its own loader decodes BC1 alpha properly.
	//
	//DXT5 keeps the alpha in its own block, so it costs twice DXT1 and is not open to
	//interpretation.
	//One colour as a BC1/BC3 colour block that decodes back to it - see the note inside.
	//Endpoint 0 always the larger, with the palette index to fill all sixteen texels with.
	void FitFlatColour565(unsigned char r, unsigned char g, unsigned char b,
		unsigned short& end0Out, unsigned short& end1Out, unsigned char& indexOut)
	{
		//THE FLAT COLOUR, ENCODED SO IT DECODES BACK TO ITSELF - NOT TRUNCATED TO 565.
		//
		//Reported 2026-09-13 as matte black plastic coming out GREEN. Dropping the low bits gave
		//(13,13,13) five bits of red, six of green and five of blue: 1, 3, 1, which decodes to
		//(8,12,8) - half as much green again as red, and on a colour that dark the error IS the
		//colour. Every stamped dark material on every car carried it.
		//
		//A block of one colour does not need both endpoints equal. Each channel gets its own
		//endpoints either side of the target, and every texel uses the same palette entry - the
		//endpoint itself or one of the two thirds between - chosen for the least error over all
		//three channels. That lands within about a unit of the requested colour, so a grey
		//stays grey.
		unsigned short end0 = 0, end1 = 0;
		unsigned char paletteIndex = 0;
		{
			const int want[3] = { r, g, b };
			const int bitsPer[3] = { 5, 6, 5 };

			int bestError = 1 << 30;

			for (int index = 0; index < 4; index++)
			{
				int error = 0;
				int chosen0[3] = { 0, 0, 0 }, chosen1[3] = { 0, 0, 0 };

				for (int c = 0; c < 3; c++)
				{
					const int levels = (1 << bitsPer[c]) - 1;
					const int lo = (want[c] * levels) / 255;
					const int hi = lo < levels ? lo + 1 : lo;
					const int options[2] = { lo, hi };

					int channelBest = 1 << 30;

					for (int i0 = 0; i0 < 2; i0++)
					{
						for (int i1 = 0; i1 < 2; i1++)
						{
							const int q0 = options[i0], q1 = options[i1];

							//565 to 888 exactly as the decoder expands it
							const int e0 = bitsPer[c] == 6 ? ((q0 << 2) | (q0 >> 4)) : ((q0 << 3) | (q0 >> 2));
							const int e1 = bitsPer[c] == 6 ? ((q1 << 2) | (q1 >> 4)) : ((q1 << 3) | (q1 >> 2));

							const int value = index == 0 ? e0 : index == 1 ? e1
								: index == 2 ? (2 * e0 + e1) / 3 : (e0 + 2 * e1) / 3;

							const int d = (value - want[c]) * (value - want[c]);

							if (d < channelBest)
							{
								channelBest = d;
								chosen0[c] = q0;
								chosen1[c] = q1;
							}
						}
					}

					error += channelBest;
				}

				if (error < bestError)
				{
					bestError = error;
					paletteIndex = (unsigned char)index;
					end0 = (unsigned short)((chosen0[0] << 11) | (chosen0[1] << 5) | chosen0[2]);
					end1 = (unsigned short)((chosen1[0] << 11) | (chosen1[1] << 5) | chosen1[2]);
				}
			}
		}

		//ENDPOINT 0 THE LARGER, so no decoder can read the block in BC1's three-colour mode -
		//D3D reads BC3 as four-colour whatever the order, but the showroom's own loader may not.
		//Swapping the endpoints mirrors the palette: 0 and 1 trade places, and so do 2 and 3.
		if (end0 < end1)
		{
			const unsigned short swap = end0;
			end0 = end1;
			end1 = swap;

			static const unsigned char mirrored[4] = { 1, 0, 3, 2 };
			paletteIndex = mirrored[paletteIndex];
		}
		else if (end0 == end1)
		{
			//Nothing between two equal endpoints but the endpoint itself
			paletteIndex = 0;
		}

		end0Out = end0;
		end1Out = end1;
		indexOut = paletteIndex;
	}


	bool BuildDdsBc3Flat(std::vector<unsigned char>& out,
		unsigned char r, unsigned char g, unsigned char b,
		const std::vector<unsigned char>& mask, unsigned int width, unsigned int height,
		unsigned char threshold, unsigned char solid = 255)
	{
		if (width == 0 || height == 0 || mask.size() < (size_t)width * height)
		{
			return false;
		}

		unsigned short end0 = 0, end1 = 0;
		unsigned char paletteIndex = 0;
		FitFlatColour565(r, g, b, end0, end1, paletteIndex);

		//Sixteen copies of the chosen index, two bits each
		const unsigned int indexBits = paletteIndex * 0x55555555u;

		const unsigned int blocksX = (width + 3) / 4;
		const unsigned int blocksY = (height + 3) / 4;

		out.clear();
		out.reserve(128 + (size_t)blocksX * blocksY * 16);

		BuildDdsHeader(out, width, height, "DXT5", (unsigned int)((size_t)blocksX * blocksY * 16));

		for (unsigned int by = 0; by < blocksY; by++)
		{
			for (unsigned int bx = 0; bx < blocksX; bx++)
			{
				//alpha0 > alpha1 selects the eight-value mode, where index 0 reads back as
				//alpha0 and index 1 as alpha1 - so opaque and cut need one bit between them.
				//`solid` is 255 for an opaque part and the glass opacity for a lens, which
				//must stay see-through where the stamp does not cut it.
				out.push_back(solid > 0 ? solid : (unsigned char)1);
				out.push_back(0);

				//Sixteen three-bit indices, texel zero in the low bits
				unsigned long long bits = 0;

				for (int t = 0; t < 16; t++)
				{
					const unsigned int x = bx * 4 + (t % 4);
					const unsigned int y = by * 4 + (t / 4);

					unsigned char alpha = 255;

					if (x < width && y < height)
					{
						alpha = mask[(size_t)y * width + x];
					}

					if (alpha < threshold)
					{
						bits |= (unsigned long long)1 << (t * 3);
					}
				}

				for (int byteIndex = 0; byteIndex < 6; byteIndex++)
				{
					out.push_back((unsigned char)((bits >> (byteIndex * 8)) & 0xFF));
				}

				//The colour half. BC3 always reads its colour block in the four-colour
				//mode, whatever the endpoint order, so the blended entries are always there
				//and there is no transparent slot to be misread.
				out.push_back((unsigned char)(end0 & 0xFF));
				out.push_back((unsigned char)(end0 >> 8));
				out.push_back((unsigned char)(end1 & 0xFF));
				out.push_back((unsigned char)(end1 >> 8));

				out.push_back((unsigned char)(indexBits & 0xFF));
				out.push_back((unsigned char)((indexBits >> 8) & 0xFF));
				out.push_back((unsigned char)((indexBits >> 16) & 0xFF));
				out.push_back((unsigned char)((indexBits >> 24) & 0xFF));
			}
		}

		return true;
	}


	//Expands a 565 colour exactly as a BC decoder does.
	void Expand565(unsigned short c, int rgb[3])
	{
		const int r5 = (c >> 11) & 31, g6 = (c >> 5) & 63, b5 = c & 31;
		rgb[0] = (r5 << 3) | (r5 >> 2);
		rgb[1] = (g6 << 2) | (g6 >> 4);
		rgb[2] = (b5 << 3) | (b5 >> 2);
	}


	unsigned short Quantise565(float r, float g, float b)
	{
		auto q = [](float v, int levels) -> int {
			const int x = (int)(v * levels / 255.0f + 0.5f);
			return x < 0 ? 0 : x > levels ? levels : x;
		};
		return (unsigned short)((q(r, 31) << 11) | (q(g, 63) << 5) | q(b, 31));
	}


	//Picks each texel's nearest palette entry; returns the summed squared error.
	int AssignColourIndices(const int texels[16][3], const bool counts[16],
		unsigned short end0, unsigned short end1, unsigned int& bits)
	{
		int p[4][3];
		Expand565(end0, p[0]);
		Expand565(end1, p[1]);

		for (int c = 0; c < 3; c++)
		{
			p[2][c] = (2 * p[0][c] + p[1][c]) / 3;
			p[3][c] = (p[0][c] + 2 * p[1][c]) / 3;
		}

		bits = 0;
		int total = 0;

		for (int t = 0; t < 16; t++)
		{
			int best = 1 << 30, bestIndex = 0;

			for (int k = 0; k < 4; k++)
			{
				const int dr = texels[t][0] - p[k][0];
				const int dg = texels[t][1] - p[k][1];
				const int db = texels[t][2] - p[k][2];
				const int d = dr * dr + dg * dg + db * db;

				if (d < best)
				{
					best = d;
					bestIndex = k;
				}
			}

			bits |= (unsigned int)bestIndex << (t * 2);

			if (counts[t])
			{
				total += best;
			}
		}

		return total;
	}


	//ANY RGBA IMAGE AS DXT5 - a quarter of its uncompressed size.
	//
	//Every texture this exporter rebuilt went out as raw RGBA, four bytes a texel: a masked
	//decal, a tinted image paint, a baked grain. Automation's own blocks pass through
	//compressed only while nothing touches the pixels. Measured 2026-12-01 across fifteen
	//exports, rebuilt RGBA was the largest single part of most model files - 175 of 256 MB on
	//one car - and the FoxWorks Aerovulpis carried seventeen 1920x1080 image paints at 8 MB
	//each. Kunos ships nearly everything as DXT1/DXT5, so this is the format AC is built for.
	//
	//Per 4x4 block: alpha as BC3's eight-level ramp between the block's own extremes, which
	//keeps a cutout's edge within a fourteenth of the step; colour fitted along the block's
	//principal axis and refined once by least squares - the approach of the common open
	//encoders. Texels that the alpha test will discard do not get a say in the colour, so a
	//cut edge does not drag its neighbours' colour toward whatever sat under the hole. A block
	//of one colour - every texel of a tinted plain image - is fitted exactly, as the flat
	//writer does, so a flat paint stays its colour rather than drifting a 565 step.
	bool BuildDdsBc3(std::vector<unsigned char>& out,
		const std::vector<unsigned char>& rgba, unsigned int width, unsigned int height)
	{
		if (width == 0 || height == 0 || rgba.size() < (size_t)width * height * 4)
		{
			return false;
		}

		const unsigned int blocksX = (width + 3) / 4;
		const unsigned int blocksY = (height + 3) / 4;

		out.clear();
		out.reserve(128 + (size_t)blocksX * blocksY * 16);

		BuildDdsHeader(out, width, height, "DXT5", (unsigned int)((size_t)blocksX * blocksY * 16));

		for (unsigned int by = 0; by < blocksY; by++)
		{
			for (unsigned int bx = 0; bx < blocksX; bx++)
			{
				int texels[16][3];
				int alphas[16];
				bool counts[16];

				int aMin = 255, aMax = 0;

				for (int t = 0; t < 16; t++)
				{
					//Past the edge, repeat the last row or column
					unsigned int x = bx * 4 + (t % 4);
					unsigned int y = by * 4 + (t / 4);
					if (x >= width) x = width - 1;
					if (y >= height) y = height - 1;

					const size_t s = ((size_t)y * width + x) * 4;

					texels[t][0] = rgba[s + 0];
					texels[t][1] = rgba[s + 1];
					texels[t][2] = rgba[s + 2];
					alphas[t] = rgba[s + 3];

					if (alphas[t] < aMin) aMin = alphas[t];
					if (alphas[t] > aMax) aMax = alphas[t];
				}

				//--- alpha ---
				out.push_back((unsigned char)aMax);
				out.push_back((unsigned char)aMin);

				{
					unsigned long long bits = 0;

					if (aMax > aMin)
					{
						//Eight-value mode: index 0 = aMax, 1 = aMin, 2..7 the six between
						int level[8];
						level[0] = aMax;
						level[1] = aMin;

						for (int k = 1; k <= 6; k++)
						{
							level[k + 1] = ((7 - k) * aMax + k * aMin) / 7;
						}

						for (int t = 0; t < 16; t++)
						{
							int best = 1 << 30, bestIndex = 0;

							for (int k = 0; k < 8; k++)
							{
								const int d = alphas[t] > level[k] ? alphas[t] - level[k] : level[k] - alphas[t];

								if (d < best)
								{
									best = d;
									bestIndex = k;
								}
							}

							bits |= (unsigned long long)bestIndex << (t * 3);
						}
					}

					for (int k = 0; k < 6; k++)
					{
						out.push_back((unsigned char)((bits >> (k * 8)) & 0xFF));
					}
				}

				//--- colour ---
				int counted = 0;

				for (int t = 0; t < 16; t++)
				{
					counts[t] = alphas[t] >= 85;
					if (counts[t]) counted++;
				}

				//A block the alpha test throws away entirely: any colour will do, but fit it
				//to all sixteen so a blended edge still has something sensible under it
				if (counted == 0)
				{
					for (int t = 0; t < 16; t++) counts[t] = true;
					counted = 16;
				}

				bool flat = true;
				int first = -1;

				for (int t = 0; t < 16 && flat; t++)
				{
					if (!counts[t]) continue;
					if (first < 0) { first = t; continue; }

					if (texels[t][0] != texels[first][0] || texels[t][1] != texels[first][1]
						|| texels[t][2] != texels[first][2])
					{
						flat = false;
					}
				}

				unsigned short end0 = 0, end1 = 0;
				unsigned int colourBits = 0;

				if (flat)
				{
					unsigned char index = 0;
					FitFlatColour565((unsigned char)texels[first][0], (unsigned char)texels[first][1],
						(unsigned char)texels[first][2], end0, end1, index);

					//Every texel - the discarded ones too - on the one entry
					colourBits = index * 0x55555555u;
				}
				else
				{
					//Principal axis of the counted texels, by power iteration
					float mean[3] = { 0, 0, 0 };

					for (int t = 0; t < 16; t++)
					{
						if (!counts[t]) continue;
						for (int c = 0; c < 3; c++) mean[c] += (float)texels[t][c];
					}

					for (int c = 0; c < 3; c++) mean[c] /= (float)counted;

					float cov[6] = { 0, 0, 0, 0, 0, 0 };

					for (int t = 0; t < 16; t++)
					{
						if (!counts[t]) continue;
						const float r = texels[t][0] - mean[0];
						const float g = texels[t][1] - mean[1];
						const float b = texels[t][2] - mean[2];
						cov[0] += r * r; cov[1] += r * g; cov[2] += r * b;
						cov[3] += g * g; cov[4] += g * b; cov[5] += b * b;
					}

					float axis[3] = { 1.0f, 1.0f, 1.0f };

					for (int iteration = 0; iteration < 8; iteration++)
					{
						const float x = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
						const float y = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
						const float z = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
						const float length = sqrtf(x * x + y * y + z * z);

						if (length < 1e-6f)
						{
							break;
						}

						axis[0] = x / length; axis[1] = y / length; axis[2] = z / length;
					}

					float lo = 1e30f, hi = -1e30f;

					for (int t = 0; t < 16; t++)
					{
						if (!counts[t]) continue;
						const float d = (texels[t][0] - mean[0]) * axis[0]
							+ (texels[t][1] - mean[1]) * axis[1] + (texels[t][2] - mean[2]) * axis[2];
						if (d < lo) lo = d;
						if (d > hi) hi = d;
					}

					float a[3], b[3];

					for (int c = 0; c < 3; c++)
					{
						a[c] = mean[c] + axis[c] * hi;
						b[c] = mean[c] + axis[c] * lo;
					}

					end0 = Quantise565(a[0], a[1], a[2]);
					end1 = Quantise565(b[0], b[1], b[2]);

					if (end0 < end1)
					{
						const unsigned short swap = end0; end0 = end1; end1 = swap;
					}

					int error = AssignColourIndices(texels, counts, end0, end1, colourBits);

					//One least-squares pass: the endpoints that best fit the indices just chosen
					if (end0 != end1)
					{
						static const float weight0[4] = { 1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f };

						float aa = 0, bb = 0, ab = 0;
						float ax[3] = { 0, 0, 0 }, bx3[3] = { 0, 0, 0 };

						for (int t = 0; t < 16; t++)
						{
							if (!counts[t]) continue;
							const float w0 = weight0[(colourBits >> (t * 2)) & 3];
							const float w1 = 1.0f - w0;
							aa += w0 * w0; bb += w1 * w1; ab += w0 * w1;

							for (int c = 0; c < 3; c++)
							{
								ax[c] += w0 * texels[t][c];
								bx3[c] += w1 * texels[t][c];
							}
						}

						const float det = aa * bb - ab * ab;

						if (fabsf(det) > 1e-6f)
						{
							float n0[3], n1[3];

							for (int c = 0; c < 3; c++)
							{
								n0[c] = (ax[c] * bb - bx3[c] * ab) / det;
								n1[c] = (bx3[c] * aa - ax[c] * ab) / det;
							}

							unsigned short r0 = Quantise565(n0[0], n0[1], n0[2]);
							unsigned short r1 = Quantise565(n1[0], n1[1], n1[2]);

							if (r0 < r1)
							{
								const unsigned short swap = r0; r0 = r1; r1 = swap;
							}

							if (r0 != r1)
							{
								unsigned int refinedBits = 0;
								const int refinedError = AssignColourIndices(texels, counts, r0, r1, refinedBits);

								if (refinedError < error)
								{
									end0 = r0; end1 = r1; colourBits = refinedBits; error = refinedError;
								}
							}
						}
					}

					//Equal endpoints after quantising: only entry 0 is that colour
					if (end0 == end1)
					{
						colourBits = 0;
					}
				}

				out.push_back((unsigned char)(end0 & 0xFF));
				out.push_back((unsigned char)(end0 >> 8));
				out.push_back((unsigned char)(end1 & 0xFF));
				out.push_back((unsigned char)(end1 >> 8));

				out.push_back((unsigned char)(colourBits & 0xFF));
				out.push_back((unsigned char)((colourBits >> 8) & 0xFF));
				out.push_back((unsigned char)((colourBits >> 16) & 0xFF));
				out.push_back((unsigned char)((colourBits >> 24) & 0xFF));
			}
		}

		return true;
	}


	//Big enough to be worth compressing. Below this the bytes do not matter, and small
	//textures are where the few that carry fine text - dials, plates - tend to sit.
	bool WorthCompressing(unsigned int width, unsigned int height)
	{
		return (unsigned long long)width * height >= 256ull * 256ull;
	}


	//A rebuilt colour texture: DXT5 when it is big enough to matter, raw RGBA otherwise.
	bool BuildDdsImage(std::vector<unsigned char>& out,
		const std::vector<unsigned char>& rgba, unsigned int width, unsigned int height)
	{
		return WorthCompressing(width, height)
			? BuildDdsBc3(out, rgba, width, height)
			: BuildDdsUncompressed(out, rgba, width, height);
	}


	//Automation's own compressed data, wrapped rather than converted. Only the top mip is
	//taken - the rest of the chain is what softens a cutout edge away.
	bool BuildDdsPassthrough(std::vector<unsigned char>& out, const AuCarExpTexture* texture)
	{
		if (!texture || !texture->GetPixelBuffer())
		{
			return false;
		}

		const char* fourcc = nullptr;
		unsigned int blockBytes = 0;

		switch (texture->GetFormat())
		{
		case AuCarExpPixelFormat_DXT1: fourcc = "DXT1"; blockBytes = 8;  break;
		case AuCarExpPixelFormat_DXT2: fourcc = "DXT2"; blockBytes = 16; break;
		case AuCarExpPixelFormat_DXT3: fourcc = "DXT3"; blockBytes = 16; break;
		case AuCarExpPixelFormat_DXT4: fourcc = "DXT4"; blockBytes = 16; break;
		case AuCarExpPixelFormat_DXT5: fourcc = "DXT5"; blockBytes = 16; break;
		default: return false;
		}

		const unsigned int width = texture->GetWidth();
		const unsigned int height = texture->GetHeight();

		if (width == 0 || height == 0)
		{
			return false;
		}

		const size_t topMip = (size_t)((width + 3) / 4) * ((height + 3) / 4) * blockBytes;

		if (topMip > texture->GetBufferSize())
		{
			return false;
		}

		out.clear();
		out.reserve(128 + topMip);

		BuildDdsHeader(out, width, height, fourcc, (unsigned int)topMip);

		const unsigned char* base = (const unsigned char*)texture->GetPixelBuffer();

		out.insert(out.end(), base, base + topMip);

		return true;
	}


	bool BuildSolidTexture(std::vector<unsigned char>& outBytes,
		unsigned char r, unsigned char g, unsigned char b, unsigned char a = 255,
		const std::vector<unsigned char>* mask = nullptr,
		unsigned int maskWidth = 0, unsigned int maskHeight = 0)
	{
		outBytes.clear();

		//GDI+ has to be started here. Every image helper in this plugin starts and stops
		//it around its own work, so by the time the model is written at the end of the
		//export it has been shut down again - calling into it cold is an access violation
		//inside gdiplus.dll, which is exactly how this crashed Automation the first time.
		Gdiplus::GdiplusStartupInput startupInput;
		ULONG_PTR token = 0;

		if (Gdiplus::GdiplusStartup(&token, &startupInput, nullptr) != Gdiplus::Ok)
		{
			return false;
		}

		CLSID clsid;

		if (GetEncoderClsid(L"image/png", &clsid) < 0)
		{
			Gdiplus::GdiplusShutdown(token);
			return false;
		}

		IStream* stream = nullptr;

		if (CreateStreamOnHGlobal(nullptr, TRUE, &stream) != S_OK || !stream)
		{
			Gdiplus::GdiplusShutdown(token);
			return false;
		}

		bool ok = false;

		{
			//A cutout mask has to keep its own resolution - an 8x8 swatch cannot describe
			//the shape of a vent aperture - so the bitmap grows to the mask when there is
			//one. Without a mask it stays a swatch, because that is all a flat colour needs.
			const bool haveMask = mask && maskWidth > 0 && maskHeight > 0
				&& mask->size() >= (size_t)maskWidth * maskHeight;

			const unsigned int width = haveMask ? maskWidth : 8;
			const unsigned int height = haveMask ? maskHeight : 8;

			Gdiplus::Bitmap bitmap((INT)width, (INT)height, PixelFormat32bppARGB);
			Gdiplus::Graphics graphics(&bitmap);

			//The alpha is what the shader samples - to decide how much of the glass you can
			//see through on ksPerPixelAlpha, or whether to discard the pixel entirely on
			//ksPerPixelAT. A fully opaque texture on either is just a wall.
			graphics.Clear(Gdiplus::Color(a, r, g, b));

			if (haveMask)
			{
				//The colour stays flat until real diffuse maps are exported; only the
				//alpha carries information, and that is what cuts the hole.
				Gdiplus::BitmapData locked;
				Gdiplus::Rect area(0, 0, (INT)width, (INT)height);

				if (bitmap.LockBits(&area, Gdiplus::ImageLockModeWrite,
					PixelFormat32bppARGB, &locked) == Gdiplus::Ok)
				{
					for (unsigned int y = 0; y < height; y++)
					{
						unsigned char* row = (unsigned char*)locked.Scan0 + (size_t)y * locked.Stride;

						for (unsigned int x = 0; x < width; x++)
						{
							const unsigned char alpha = (*mask)[(size_t)y * width + x];

							//32bppARGB is stored BGRA in memory, and NOT premultiplied,
							//so the colour bytes stay as they are
							row[(size_t)x * 4 + 0] = b;
							row[(size_t)x * 4 + 1] = g;
							row[(size_t)x * 4 + 2] = r;
							row[(size_t)x * 4 + 3] = alpha;
						}
					}

					bitmap.UnlockBits(&locked);
				}
			}

			if (bitmap.Save(stream, &clsid, nullptr) == Gdiplus::Ok)
			{
				STATSTG stats = {};

				if (stream->Stat(&stats, STATFLAG_NONAME) == S_OK)
				{
					const ULONG size = (ULONG)stats.cbSize.QuadPart;

					LARGE_INTEGER zero = {};
					stream->Seek(zero, STREAM_SEEK_SET, nullptr);

					outBytes.resize(size);

					ULONG read = 0;

					if (stream->Read(outBytes.data(), size, &read) == S_OK && read == size)
					{
						ok = true;
					}
				}
			}
		}

		stream->Release();

		Gdiplus::GdiplusShutdown(token);

		if (!ok)
		{
			outBytes.clear();
		}

		return ok;
	}


	void WriteMaterials(Buffer& out, unsigned char r, unsigned char g, unsigned char b)
	{
		std::vector<unsigned char> texture;

		const bool hasTexture = BuildSolidTexture(texture, r, g, b);

		if (hasTexture)
		{
			out.Int(1);
			out.Int(1);                          //texture type
			out.String("placeholder.png");
			out.Int((int)texture.size());
			out.RawBytes(texture.data(), texture.size());
		}
		else
		{
			out.Int(0);
		}

		out.Int(1);              //one material
		out.String("placeholder");
		out.String("ksPerPixel");
		out.Short(0);            //alpha blend mode
		out.Int(0);              //version > 4 only

		out.Int(5);

		const char* names[5] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP", "ksEmissive" };
		const float values[5] = { 0.4f, 0.5f, 0.2f, 20.0f, 0.0f };

		for (int i = 0; i < 5; i++)
		{
			out.String(names[i]);
			out.Float(values[i]);

			//36 bytes the readers step over - a colour the shader does not use here
			for (int pad = 0; pad < 9; pad++)
			{
				out.Float(0.0f);
			}
		}

		if (hasTexture)
		{
			out.Int(1);
			out.String("txDiffuse");
			out.Int(0);
			out.String("placeholder.png");
		}
		else
		{
			out.Int(0);
		}
	}


	bool WriteFile(const wchar_t* fullFilename, const Buffer& buffer)
	{
		FILE* file = nullptr;

		if (_wfopen_s(&file, fullFilename, L"wb") != 0 || !file)
		{
			return false;
		}

		const std::vector<unsigned char>& data = buffer.Data();

		fwrite(data.data(), 1, data.size(), file);
		fclose(file);

		return true;
	}


	AuExpKn5::Bounds Fallback(const AuExpKn5::Bounds& bounds)
	{
		if (bounds.IsValid())
		{
			return bounds;
		}

		//A generic hatchback, so a missing bounding box still produces a loadable car
		AuExpKn5::Bounds generic;

		generic.minX = -0.85f; generic.maxX = 0.85f;
		generic.minY = 0.0f;   generic.maxY = 1.35f;
		generic.minZ = -2.05f; generic.maxZ = 2.05f;

		return generic;
	}
}


bool AuExpKn5::WritePlaceholderCar(const wchar_t* fullFilename, const Bounds& rawBounds,
	const Geometry& geometry, unsigned char r, unsigned char g, unsigned char b)
{
	Bounds bounds = Fallback(rawBounds);

	//Wheel and axle positions come from the Lua when it supplied them, because the
	//bounding box can only ever approximate where the axles are
	const bool haveGeometry = geometry.IsValid();

	const float halfTrackFront = haveGeometry ? geometry.trackFront * 0.5f : (bounds.maxX - bounds.minX) * 0.44f;
	const float halfTrackRear = haveGeometry ? geometry.trackRear * 0.5f : halfTrackFront;
	//The axles sit at plus and minus half the wheelbase from the MODEL origin, which is
	//the wheelbase midpoint. axleFront/axleRear are measured from the centre of gravity
	//instead, and using those put both wheels 0.107 m ahead of their arches - the CG is
	//not the model origin, and car.ini's GRAPHICS_OFFSET Z is what reconciles the two.
	const float halfWheelbase = (geometry.wheelbase > 1.0f) ? geometry.wheelbase * 0.5f : 1.2f;

	const float frontAxleZ = haveGeometry ? halfWheelbase : bounds.maxZ * 0.68f;
	const float rearAxleZ = haveGeometry ? -halfWheelbase : bounds.minZ * 0.68f;

	const float radiusFront = haveGeometry ? geometry.wheelRadiusFront : 0.31f;
	const float radiusRear = haveGeometry ? geometry.wheelRadiusRear : 0.31f;
	const float widthFront = haveGeometry ? geometry.tyreWidthFront : 0.20f;
	const float widthRear = haveGeometry ? geometry.tyreWidthRear : 0.20f;

	//The model's origin is the GROUND, not the centre of gravity. Kunos wheel dummies sit
	//at +0.2981 on a car with a 0.305 m tyre - i.e. one radius up from the origin - and
	//every stock car then declares GRAPHICS_OFFSET Y of about minus its CG height to line
	//the model up with the physics. An earlier version shifted the model down by the CG
	//height instead, which is the same correction applied in the wrong place.
	const float wheelYFront = radiusFront;
	const float wheelYRear = radiusRear;

	Buffer out;

	const char magic[6] = { 's', 'c', '6', '9', '6', '9' };

	for (int i = 0; i < 6; i++)
	{
		out.Byte((unsigned char)magic[i]);
	}

	out.Int(6);
	out.Int(0);

	WriteMaterials(out, r, g, b);

	//A root dummy, the BODY branch, then the eight wheel and suspension dummies AC looks
	//for. Each WHEEL dummy now carries a wheel so the graphics radius is measurable.
	WriteDummy(out, "FBX: model.fbx", 9, 0.0f, 0.0f, 0.0f);

	WriteDummy(out, "BODY", 1, 0.0f, 0.0f, 0.0f);
	WriteBoxMesh(out, "BODY", bounds);

	//+X is left and +Z is forward, read straight off a working car's wheel dummies
	const char* wheelNames[4] = { "WHEEL_LF", "WHEEL_RF", "WHEEL_LR", "WHEEL_RR" };
	const char* meshNames[4] = { "WHEEL_LF_MESH", "WHEEL_RF_MESH", "WHEEL_LR_MESH", "WHEEL_RR_MESH" };
	const char* suspNames[4] = { "SUSP_LF", "SUSP_RF", "SUSP_LR", "SUSP_RR" };

	const float wheelX[4] = { halfTrackFront, -halfTrackFront, halfTrackRear, -halfTrackRear };
	const float wheelZ[4] = { frontAxleZ, frontAxleZ, rearAxleZ, rearAxleZ };
	const float wheelY[4] = { wheelYFront, wheelYFront, wheelYRear, wheelYRear };
	const float wheelR[4] = { radiusFront, radiusFront, radiusRear, radiusRear };
	const float wheelW[4] = { widthFront, widthFront, widthRear, widthRear };

	for (int i = 0; i < 4; i++)
	{
		WriteDummy(out, wheelNames[i], 1, wheelX[i], wheelY[i], wheelZ[i]);
		WriteWheelMesh(out, meshNames[i], wheelR[i], wheelW[i]);
	}

	for (int i = 0; i < 4; i++)
	{
		WriteDummy(out, suspNames[i], 0, wheelX[i], wheelY[i], wheelZ[i]);
	}

	return WriteFile(fullFilename, out);
}

//Writes the car with real geometry. Structurally identical to the placeholder - the same
//root, the same eight wheel and suspension dummies - with the BODY branch carrying every
//chunk Automation handed over instead of a single box.
//A BRUSHED, POLISHED, MACHINED OR ANODIZED SURFACE - one whose character is DIRECTIONAL.
//
//The keyword list is small and deliberately so. It is not trying to catch every metal;
//it is trying to catch the ones where the finish runs one way, because those are the two
//places the exporter has to treat them differently from every other surface:
//
//  - ShadeValuesFor gives them their own measured shade row. They are the brightest of
//    the three metal classes and were previously the darkest.
//  - the uv re-projection must NOT square their tiling. Automation ships these as an
//    isotropic noise map and stretches it with the uvs, so the anisotropy IS the finish -
//    squaring it turns a brush grain into speckle.
bool AuExpKn5::IsMetalClass(const char* shadeClass)
{
	return strcmp(shadeClass, "metal") == 0 || strcmp(shadeClass, "brightmetal") == 0
		|| strcmp(shadeClass, "brushedmetal") == 0 || strcmp(shadeClass, "chrome") == 0;
}


float AuExpKn5::StampCutFraction(const AuCarExpTexture* stamp, int stampChannel,
	const MeshPart& part)
{
	if (stamp == nullptr || stampChannel < 0 || stampChannel > 3 || part.vertices.empty())
	{
		return -1.0f;
	}

	//Decoded once per layer per export - this is asked of every fixture wearing a stamped material
	static const AuCarExpTexture* cachedTexture = nullptr;
	static int cachedChannel = -1;
	static std::vector<unsigned char> cached;
	static unsigned int cw = 0, ch = 0;

	if (cachedTexture != stamp || cachedChannel != stampChannel)
	{
		//Same layer order as the writer's: index 0 is blue - see the note where it cuts
		const AuCarExpPixelChannel layerChannels[4] =
		{
			AuCarExpPixelChannel_B, AuCarExpPixelChannel_G,
			AuCarExpPixelChannel_R, AuCarExpPixelChannel_A
		};

		cached.clear();
		cw = ch = 0;

		if (!ReadOpacityMask(stamp, layerChannels[stampChannel], 1.0f, cached, cw, ch))
		{
			cachedTexture = nullptr;
			return -1.0f;
		}

		cachedTexture = stamp;
		cachedChannel = stampChannel;
	}

	if (cw == 0 || ch == 0)
	{
		return -1.0f;
	}

	//The stamp holds TRANSPARENCY: above half is a hole
	size_t cut = 0;

	for (size_t v = 0; v < part.vertices.size(); v++)
	{
		float u = part.vertices[v].u1, w = part.vertices[v].v1;
		u = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
		w = w < 0.0f ? 0.0f : (w > 1.0f ? 1.0f : w);

		unsigned int x = (unsigned int)(u * (float)(cw - 1) + 0.5f);
		unsigned int y = (unsigned int)(w * (float)(ch - 1) + 0.5f);

		if (cached[(size_t)y * cw + x] > 127)
		{
			cut++;
		}
	}

	return (float)cut / (float)part.vertices.size();
}


bool AuExpKn5::IsBrushedFinish(const std::string& materialName)
{
	return materialName.find("Brushed") != std::string::npos
		|| materialName.find("Polished") != std::string::npos
		|| materialName.find("Machined") != std::string::npos
		|| materialName.find("Anodized") != std::string::npos;
}


bool AuExpKn5::WriteCarModel(const wchar_t* fullFilename, const Model& model,
	const Geometry& geometry, const Bounds& rawBounds)
{
	if (!model.IsValid())
	{
		return false;
	}

	const Bounds bounds = Fallback(rawBounds);
	const bool haveGeometry = geometry.IsValid();

	//The livery's textures are read blue-green-red - see g_BgraTextures
	g_BgraTextures.clear();

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (model.materials[i].name.find("RenderedLivery") == std::string::npos)
		{
			continue;
		}

		const AuCarExpTexture* own[] = { model.materials[i].diffuseTexture,
			model.materials[i].normalTexture, model.materials[i].opacityTexture,
			model.materials[i].roughTexture, model.materials[i].metalTexture,
			model.materials[i].aoTexture };

		for (const AuCarExpTexture* t : own)
		{
			if (t != nullptr && t != model.stampTexture)
			{
				g_BgraTextures.insert(t);
			}
		}
	}

	//Half the track unless the hubs said otherwise - see the note where the planes are worked
	//out. Automation's rear track figure put the rear wheels 3 cm inside where its own rear
	//hub is, which opens a visible gap between the tyre and the arch.
	//THE FLOOR IS 0.001, NOT 0.1, AND THAT DISTINCTION IS THE WHOLE THREE-WHEELER BUG.
	//
	//These planes are set ONLY when one was actually measured, so any non-zero value is a
	//real measurement and zero means "none". The 0.1 floor conflated "not measured" with
	//"very small", and a car with one central wheel measures about 0.026 - so the wheels you
	//SEE fell back to Automation's reported track and stayed 1.32 m apart while the physics
	//track, the tyre width and the WHEEL_xx dummies had all been corrected.
	//
	//This is the FIFTH copy of the same guard. The others are in ExportManager: the plane
	//selection, the TRACK token, HalfTrack, and the report's own wheel-planes line. Fixing
	//them one at a time as each symptom appeared took three exports; grepping for
	//`wheelPlaneFront|wheelPlaneRear` finds all of them at once.
	const float halfTrackFront = geometry.wheelPlaneFront > 0.001f ? geometry.wheelPlaneFront
		: (haveGeometry ? geometry.trackFront * 0.5f : (bounds.maxX - bounds.minX) * 0.44f);

	const float halfTrackRear = geometry.wheelPlaneRear > 0.001f ? geometry.wheelPlaneRear
		: (haveGeometry ? geometry.trackRear * 0.5f : halfTrackFront);
	//The axles sit at plus and minus half the wheelbase from the MODEL origin, which is
	//the wheelbase midpoint. axleFront/axleRear are measured from the centre of gravity
	//instead, and using those put both wheels 0.107 m ahead of their arches - the CG is
	//not the model origin, and car.ini's GRAPHICS_OFFSET Z is what reconciles the two.
	const float halfWheelbase = (geometry.wheelbase > 1.0f) ? geometry.wheelbase * 0.5f : 1.2f;

	const float frontAxleZ = haveGeometry ? halfWheelbase : bounds.maxZ * 0.68f;
	const float rearAxleZ = haveGeometry ? -halfWheelbase : bounds.minZ * 0.68f;

	const float radiusFront = haveGeometry ? geometry.wheelRadiusFront : 0.31f;
	const float radiusRear = haveGeometry ? geometry.wheelRadiusRear : 0.31f;
	const float widthFront = haveGeometry ? geometry.tyreWidthFront : 0.20f;
	const float widthRear = haveGeometry ? geometry.tyreWidthRear : 0.20f;

	Buffer out;

	const char magic[6] = { 's', 'c', '6', '9', '6', '9' };

	for (int i = 0; i < 6; i++)
	{
		out.Byte((unsigned char)magic[i]);
	}

	out.Int(6);
	out.Int(0);

	//One flat texture per material, in that material's own colour. Real textures are the
	//next step; this at least gives every part of the car its own paint rather than one
	//shared grey, and keeps every material with the txDiffuse slot AC's shader samples.
	std::vector<std::vector<unsigned char>> textures;

	//Cutout-carrying normal maps for car paint - see the note where they are built
	//Flat textures written for every car: three txMaps, one flat normal, one detail
	const int PLACEHOLDER_COUNT = 8;

	std::vector<std::vector<unsigned char> > paintNormals(model.materials.size());
	textures.resize(model.materials.size());

	//Which materials ended up on the stamp, and therefore need their vertices to ship the
	//SECOND uv set. Decided here rather than at capture because it depends on texture
	//pixels, which are not valid until the export ends.
	std::vector<char> useStamp(model.materials.size(), 0);

	int textureCount = 0;

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		//Glass gets a translucent texture. ksPerPixelReflection carries the fresnel
		//reflections that make a window read AS a window, so the alpha only has to supply
		//the tint - a stock glass.dds is in this range too. Raise it if the glass is hard
		//to see from outside, lower it if it is hard to see THROUGH from the seat.
		//Not all glass is a windscreen. A tail light lens is glass too, and the stock
		//windscreen values - ksAmbient and ksDiffuse at 0.1, alpha 120 - throw away almost
		//all of its colour, which is why red brake lights came out a flat grey.
		//
		//The two are told apart by their tint. A windscreen is dark and neutral (161619 on
		//this car); a lens is either bright or saturated (99140F red, EA7C00 amber,
		//F2F2F2 clear-white). Measured, not guessed from the material name.
		const int tintR = model.materials[i].r;
		const int tintG = model.materials[i].g;
		const int tintB = model.materials[i].b;

		const int tintMax = (tintR > tintG ? (tintR > tintB ? tintR : tintB) : (tintG > tintB ? tintG : tintB));
		const int tintMin = (tintR < tintG ? (tintR < tintB ? tintR : tintB) : (tintG < tintB ? tintG : tintB));

		const int luminance = (tintR * 3 + tintG * 6 + tintB) / 10;

		//The same question the shader values ask further down, and the same answer: a lamp
		//material is a lens whatever colour it is, and saturation is the fallback for a
		//coloured pane that is not one of Automation's four lamp materials.
		//
		//This decides nothing about OPACITY. A neutral lamp cover has to stay see-through
		//because its colour comes from the bulb BEHIND it, and treating those as opaque
		//lenses once turned every light into a solid white blob.
		const bool lens = model.materials[i].transparent
			&& (IsLampMaterial(model.materials[i].name) || (tintMax - tintMin) > 40);

		(void)lens;
		(void)luminance;

		//AUTOMATION CARRIES THE GLASS OPACITY, IN THE TOP BYTE OF THE TINT.
		//
		//Only bits 0-23 were read as the colour and bits 24-31 thrown away, and glass got a
		//flat 205 if its tint was coloured and 120 otherwise. Measured across the test car,
		//that byte is unmistakably an alpha, high meaning opaque:
		//
		//    FixtureGlass_Headlight_006   C7C9C9   0x11   17     a clear cover
		//    FixtureGlass_Headlight_007   A2A3A2   0x14   20     a clear cover
		//    FixtureGlass_Indicatorlight  EA7C00   0xB2  178
		//    FixtureGlass_Brakelight_008  99140F   0xE5  229     a solid red lens
		//    FixtureGlass_Reversinglight  F2F2F2   0xF4  244
		//    RayTrace_Glass_Inst          161619   0xC9  201     a dark tinted window
		//
		//Headlight covers near nothing, coloured lenses near solid: exactly what those parts
		//are. The flat 120 made every headlight cover six times too opaque, which is the same
		//"solid white blob" the saturation test below was written to work around - it was
		//treating a symptom of throwing this away.
		//
		//Clamped only at the ends: fully transparent glass cannot be seen at all and fully
		//opaque glass is a painted panel, and neither is ever what was meant.
		const unsigned int tintAlpha = (model.materials[i].rawTint >> 24) & 0xFF;

		unsigned char glassAlpha = (unsigned char)(tintAlpha < 8 ? 8
			: (tintAlpha > 250 ? 250 : tintAlpha));

		//A LENS WITH ITS OWN TEXTURE IS FROSTED, AND AC CANNOT SCATTER.
		//
		//The alpha above is faithful and the values are unmistakable - clear covers arrive at
		//17 to 20, coloured lenses at 178 to 244. A FLUTED or frosted lens sits between them,
		//at 127 on the car this was found on, and Automation still renders it opaque-looking
		//because it scatters light through the fluting. AC's glass shader does not scatter,
		//so that same 127 simply shows whatever is behind - which on that car was the grille,
		//and read as the grille clipping into the headlight. It was not: only ten of its two
		//hundred and fifty four vertices are anywhere near the lamp.
		//
		//So a lens that brought a REAL map is made substantially opaque, because that map IS
		//its appearance. A clear cover - whose map is the flat 2x2 stand-in - keeps its alpha
		//untouched, because seeing through one is the entire point of it.
		//
		//Not made solid: it is still glass, and a fully opaque pane is a painted panel.
		if (model.materials[i].transparent
			&& model.materials[i].diffuseTexture
			&& model.materials[i].diffuseTexture->GetWidth() >= 64
			&& glassAlpha < 235)
		{
			glassAlpha = 235;
		}

		const unsigned char alpha = model.materials[i].transparent
			? glassAlpha
			: (unsigned char)255;

		if (model.materials[i].transparent)
		{
			model.materials[i].glassAlpha = glassAlpha;
		}

		//There are THREE places a cutout can come from, and a material uses exactly one
		//because a kn5 vertex carries a single UV set:
		//
		//  the DIFFUSE map's own alpha - a grille's honeycomb, a mesh vent. Indexed by
		//  UV0, and it also brings the material's real colour with it.
		//
		//  the STAMP map, one texture per car with a layer in each colour channel, holding
		//  the outline where a fixture meets the body. Indexed by UV1, and its values are
		//  TRANSPARENCY, so they invert into alpha.
		//
		//  an OPACITY map belonging to the material, used by decals and lettering. UV0.
		//
		//The diffuse alpha wins when it actually holds something, because that is the
		//detail you can see - the stamp only ever cuts the outline. Which of those is true
		//can only be decided HERE: texture pixels are not valid until the export ends, long
		//after the meshes were captured, which is why both UV sets travelled this far.
		std::vector<unsigned char> mask;
		unsigned int maskWidth = 0, maskHeight = 0;

		bool haveMask = false;

		std::vector<unsigned char> diffuse;
		unsigned int diffuseWidth = 0, diffuseHeight = 0;

		bool haveDiffuse = false;
		bool diffuseAlphaCuts = false;

		//Were the pixels CHANGED after decoding? If they were, Automation's own blocks are
		//no longer what this material wants and pass-through would throw the change away.
		//The lerp used to be the only thing that could do this and was checked on its own;
		//the grain and the drawn weave do it too.
		bool diffuseTinted = false;

		//Recorded before anything is attempted, so a material that HAS a map but could not
		//be read is distinguishable from one that never had a map
		if (model.materials[i].diffuseTexture)
		{
			const AuCarExpTexture* dt = model.materials[i].diffuseTexture;

			sprintf_s(model.materials[i].diffuseNote, "map %ux%u fmt%d %s",
				dt->GetWidth(), dt->GetHeight(), (int)dt->GetFormat(),
				dt->GetPixelBuffer() ? "pixels" : "NOPIXELS");
		}

		//CARBON DRAWS ITS OWN, AND TAKES ONLY THE TINT.
		//
		//What Automation supplies is a smooth grey ramp for the colour with the weave held as
		//relief in a clear coat normal map. Using that weave failed four times over - wrong
		//slot, wrong tiling, no mipmaps - and the pattern is generic anyway, so it is drawn
		//here instead and only the colour is kept. Two carbon materials with different tints
		//stay different, because each gets its own.
		const bool drawCarbon = strcmp(ShadeClassOf(model.materials[i]), "carbon") == 0;

		if (drawCarbon)
		{
			diffuseWidth = diffuseHeight = 256;

			//A COLOURED CARBON TINT IS NOT A TINT, IT IS A MASK COLOUR.
			//
			//Carbon is achromatic: across the 33 cars exported here Automation's own materials
			//read 464648 on 23 of them and 6C6C70 on 12 - grey to within four counts. A modded
			//material on a tester's car hands over B9FF00 instead, chartreuse, the classic
			//stand-in for "the colour comes from somewhere else", and the weave went out bright
			//yellow-green against the near-black it is in Automation.
			//
			//So a saturated tint is refused and the fleet's own carbon stands in. The threshold
			//only has to separate grey-with-rounding from a colour meant as a flag: the real
			//ones spread two and four counts across their channels, this one spreads 255.
			unsigned char cr = model.materials[i].r;
			unsigned char cg = model.materials[i].g;
			unsigned char cb = model.materials[i].b;

			const int high = cr > cg ? (cr > cb ? cr : cb) : (cg > cb ? cg : cb);
			const int low = cr < cg ? (cr < cb ? cr : cb) : (cg < cb ? cg : cb);

			const bool maskColour = high - low > 24;

			if (maskColour)
			{
				cr = 0x46; cg = 0x46; cb = 0x48;
			}

			BuildCarbonWeave(diffuse, 256, cr, cg, cb);

			haveDiffuse = true;

			sprintf_s(model.materials[i].diffuseNote,
				"drawn twill 256, tint %02X%02X%02X%s", cr, cg, cb,
				maskColour ? " (refused its own mask colour)" : "");

			//These pixels are ours, not Automation's - pass-through must not replace them
			diffuseTinted = true;
		}
		else if (DecodeTexture(model.materials[i].diffuseTexture, diffuse, diffuseWidth, diffuseHeight))
		{
			haveDiffuse = true;

			//A GREYSCALE map is a grain, not a colour, so it modulates the tint.
			//
			//Automation's PBR materials keep their character in a single-channel detail map
			//and let metallic and roughness do the rest. AC has neither, so using such a map
			//as the colour renders carbon fibre white and anodised aluminium as concrete -
			//the pattern is right, the colour is missing entirely.
			//
			//Normalising to the map's own mean and multiplying by the tint keeps the pattern
			//exactly and makes the average come out at the colour Automation chose. There is
			//no threshold to tune: it is the same operation whatever the map.
			//
			//Only for maps that really are grey. A map with colour in it - a reflector, a
			//number plate, an engine texture - is its own colour and must be left alone, and
			//a white tint would brighten it by a factor of one over its mean.

			//AN OPACITY MAP MEANS THE MAP IS ARTWORK, NOT A GRAIN.
			//
			//The grain normalisation below exists for carbon fibre and anodised metal, where
			//Automation keeps the character in a grey detail map and puts the colour in the
			//tint. Lettering, badges and decals are the opposite: the picture IS the colour,
			//and it arrives with a separate opacity map holding its shape.
			//
			//Run over one of those it does real damage. The silver lettering came out at
			//literally nought - its tint is 000000, so every texel was multiplied by zero and
			//the text rendered black - and the badge was brightened two and a quarter times
			//into a blob. The two sets separate cleanly: of the twenty materials the grain
			//fired on, the fourteen without an opacity map are carbon fibre, alcantara, a
			//grille mesh and the lights, and all six with one are text or badges.
			//
			//Both flags are wanted twice - once by the grain and once by the lerp under it -
			//so they are declared out here rather than inside either.
			const bool artwork = model.materials[i].opacityTexture != nullptr;

			//Multiplying a grain by a black tint erases it, and a black surface looks the
			//same either way - so there is nothing to gain and a map to lose
			const bool tintIsBlack = model.materials[i].r < 16
				&& model.materials[i].g < 16 && model.materials[i].b < 16;

			{
				//Averaged over the texels that are actually VISIBLE.
				//
				//A map that is mostly transparent carries whatever happened to be under the
				//transparent part, usually black, and counting that drags the mean far below
				//the artwork's own. The mean is then divided into the tint, so too low a mean
				//means too large a multiplier: the badge on the nose came out at a mean of 225
				//with everything above about half brightness clipped to white, which is exactly
				//the "used to be readable, now a white blob" it looked like.
				double sumR = 0, sumG = 0, sumB = 0, sumSat = 0;
				size_t texels = 0;

				for (size_t q = 0; q + 3 < diffuse.size(); q += 4)
				{
					if (diffuse[q + 3] < 128)
					{
						continue;
					}

					const int r = diffuse[q], g = diffuse[q + 1], b = diffuse[q + 2];

					sumR += r; sumG += g; sumB += b;

					const int hi = r > g ? (r > b ? r : b) : (g > b ? g : b);
					const int lo = r < g ? (r < b ? r : b) : (g < b ? g : b);

					sumSat += (hi - lo);
					texels++;
				}

				const bool tintIsWhite = model.materials[i].r > 245
					&& model.materials[i].g > 245 && model.materials[i].b > 245;

				const double meanSat = texels ? sumSat / (double)texels : 0.0;
				const double mean = texels ? (sumR + sumG + sumB) / (3.0 * (double)texels) : 0.0;

				//Recorded before anything is done to it, so the next report says what
				//Automation actually handed over rather than what this pass made of it
				if (texels)
				{
					sprintf_s(model.materials[i].diffuseNote + strlen(model.materials[i].diffuseNote),
						sizeof(model.materials[i].diffuseNote) - strlen(model.materials[i].diffuseNote),
						"|avg%02X%02X%02X",
						(int)(sumR / texels), (int)(sumG / texels), (int)(sumB / texels));
				}

				//A BLACK TINT OVER A GREY MAP IS A DARK SURFACE, not the map at its own brightness.
				//
				//Black tints used to skip this step altogether, on the reasoning that a black
				//surface looks the same either way. It does not: skipped, the map ships as it is.
				//Reported 2026-11-29 on the PS Lyft - its CS_Carpet_Inst is tint 000000 over a map
				//averaging B0B0B0, and the floor came out nearly white where Automation draws it
				//as dark carpet. Multiplying by pure black would erase the pattern instead, so the
				//tint is taken at 0D0D0D - the darkest colour Automation authors for a cabin
				//(MP_Plastic, MI_Plastic_Matte_DarkGrey) - which keeps the pile and makes it dark.
				const unsigned char BLACK_FLOOR = 0x0D;
				const unsigned char grainR = tintIsBlack ? BLACK_FLOOR : model.materials[i].r;
				const unsigned char grainG = tintIsBlack ? BLACK_FLOOR : model.materials[i].g;
				const unsigned char grainB = tintIsBlack ? BLACK_FLOOR : model.materials[i].b;

				//Under about 12 of 255 spread between the channels is grey to the eye
				if (texels > 0 && meanSat < 12.0 && mean > 8.0
					&& !tintIsWhite && !artwork)
				{
					//A SINGLE CHANNEL MAP MULTIPLIES; IT IS NOT NORMALISED AGAINST.
					//
					//Dividing by the map's own mean makes the result average exactly the
					//tint, which is what a fine grain over a colour wants - anodised metal,
					//alcantara, a grille. A one-channel mask is saying how much of the tint
					//survives, and normalising it throws that away: carbon came out at the
					//full tint, half again brighter than it should be, and read as pale grey
					//from any distance where it should be almost black.
					//
					//    MI_CarbonFiber_CP  tint 108 x 169/255 -> 71
					//    MI_CarbonFiber     tint  70 x 169/255 -> 46
					const double against = model.materials[i].diffuseIsMask ? 255.0 : mean;

					const double scaleR = (double)grainR / against;
					const double scaleG = (double)grainG / against;
					const double scaleB = (double)grainB / against;

					for (size_t q = 0; q + 3 < diffuse.size(); q += 4)
					{
						const double grain = (diffuse[q] + diffuse[q + 1] + diffuse[q + 2]) / 3.0;

						const double r = grain * scaleR, g = grain * scaleG, b = grain * scaleB;

						diffuse[q + 0] = (unsigned char)(r > 255.0 ? 255.0 : r);
						diffuse[q + 1] = (unsigned char)(g > 255.0 ? 255.0 : g);
						diffuse[q + 2] = (unsigned char)(b > 255.0 ? 255.0 : b);
					}

					//The average it ends up at, which is the number to read when something
					//looks too bright or too dark - the input average is printed above it
					double outR = 0, outG = 0, outB = 0;
					size_t outN = 0;

					for (size_t q = 0; q + 3 < diffuse.size(); q += 4)
					{
						outR += diffuse[q];
						outG += diffuse[q + 1];
						outB += diffuse[q + 2];
						outN++;
					}

					//The pixels no longer match Automation's blocks, so the pass-through
					//path below must rebuild rather than copy
					diffuseTinted = true;

					char note[64];

					sprintf_s(note, "|%s->%02X%02X%02X",
						model.materials[i].diffuseIsMask ? "mask" : "grain",
						outN ? (int)(outR / outN) : 0,
						outN ? (int)(outG / outN) : 0,
						outN ? (int)(outB / outN) : 0);

					//Bounded rather than fatal: an overflowing strcat_s terminates the process,
					//and no diagnostic string is worth an export.
					strncat_s(model.materials[i].diffuseNote, note, _TRUNCATE);
				}
			}

			//A CUSTOM IMAGE PAINT IS ITS PICTURE TIMES ITS COLOUR.
			//
			//Automation's "custom image" paint carries an image, a mask and a base colour, and
			//draws the image MULTIPLIED by that colour. The mask makes it artwork above, so it
			//skipped the grain pass and shipped the bare image with the colour dropped. On most
			//cars that went unnoticed - the base colour was white, so the image was the answer.
			//Reported 2026-12-01 on the FoxWorks Aerovulpis: a body built entirely of fixtures,
			//shaped by masks over a PLAIN WHITE image, with the colour in the base - 35 materials
			//tinted 0265BD over a map averaging FFFFFF, and the whole car came out white-grey in AC
			//where Automation draws it blue. Multiplied, not normalised: a picture keeps its own
			//colours under a white base, and a white picture becomes the base colour.
			if (model.materials[i].name.find("Custom_Image") != std::string::npos
				&& !(model.materials[i].r > 250 && model.materials[i].g > 250 && model.materials[i].b > 250))
			{
				const float mr = model.materials[i].r / 255.0f;
				const float mg = model.materials[i].g / 255.0f;
				const float mb = model.materials[i].b / 255.0f;

				for (size_t q = 0; q + 3 < diffuse.size(); q += 4)
				{
					diffuse[q + 0] = (unsigned char)((float)diffuse[q + 0] * mr + 0.5f);
					diffuse[q + 1] = (unsigned char)((float)diffuse[q + 1] * mg + 0.5f);
					diffuse[q + 2] = (unsigned char)((float)diffuse[q + 2] * mb + 0.5f);
				}

				diffuseTinted = true;

				char note[48];
				sprintf_s(note, "|image x %02X%02X%02X",
					model.materials[i].r, model.materials[i].g, model.materials[i].b);
				strncat_s(model.materials[i].diffuseNote, note, _TRUNCATE);
			}

			//Blend the map toward the flat tint by however much Automation asks for.
			//
			//These maps are frequently a fine grain meant to sit a few percent over the
			//colour rather than to BE the surface - anodised metal and aluminium both
			//come through that way, and used raw they render as noise. A lerp of 1 means
			//the map contributes nothing at all and the colour is the whole answer.
			const float lerp = model.materials[i].diffuseLerp;

			//Blended almost entirely away? Then the map is not worth carrying at all.
			//
			//This is a size guard as much as a visual one: a blended map cannot pass
			//through compressed, because pass-through copies Automation's blocks untouched,
			//so it has to go out uncompressed at four times the size. Eighteen of these
			//maps are 2048 square, which would be sixteen megabytes each - the flat tint
			//is both the right answer and a free one.
			if (lerp >= 0.85f)
			{
				haveDiffuse = false;
				diffuse.clear();
				diffuseWidth = 0;
				diffuseHeight = 0;

				strcpy_s(model.materials[i].maskSource, "none");
			}
			//A PART-WAY BLEND TOWARD A BLACK TINT ONLY DARKENS ARTWORK.
			//
			//TextMaterial_DiffuseSilver_Inst arrives with tint 000000 and a lerp of 0.50, and
			//its map measures A0A0A0 - which IS the silver, a material named for its diffuse
			//being one that keeps its colour in the map. Blending that halfway to black gives
			//50, and the lettering renders near enough black, which is how it looked.
			//
			//A lerp of 1.00 is left alone, because there the intent is not in doubt: the map
			//contributes nothing and the tint is the whole answer. TextMaterial_Black_Inst is
			//exactly that - tint 000000, lerp 1.00, its map also grey - and its text really is
			//meant to be black. It is only the PARTIAL blend toward pure black that has no
			//reading: nothing is authored as half a picture and half nothing.
			else if (lerp > 0.001f && lerp < 0.99f && artwork && tintIsBlack)
			{
				//left exactly as Automation's map has it
			}
			else if (lerp > 0.001f)
			{
				const float keep = lerp > 1.0f ? 0.0f : 1.0f - lerp;

				const float tr = (float)model.materials[i].r;
				const float tg = (float)model.materials[i].g;
				const float tb = (float)model.materials[i].b;

				for (size_t q = 0; q + 3 < diffuse.size(); q += 4)
				{
					diffuse[q + 0] = (unsigned char)((float)diffuse[q + 0] * keep + tr * (1.0f - keep));
					diffuse[q + 1] = (unsigned char)((float)diffuse[q + 1] * keep + tg * (1.0f - keep));
					diffuse[q + 2] = (unsigned char)((float)diffuse[q + 2] * keep + tb * (1.0f - keep));
				}
			}

			//AND THE MATERIAL'S OWN AMBIENT OCCLUSION, last, so it darkens the colour that
			//actually ships - after the grain is tinted and the lerp applied, either of which
			//would otherwise renormalise it away. See BakeAmbientOcclusion for the strength.
			//Found 2026-10-28 on four materials across the fleet, all one modded cabin set:
			//carpet, suede and two plastics, each with a 1024 square map nothing had read.
			if (haveDiffuse && !diffuse.empty() && model.materials[i].aoTexture != nullptr
				&& model.materials[i].aoMultiplier > 0.001f)
			{
				std::vector<unsigned char> occlusion;
				unsigned int ow = 0, oh = 0;

				if (DecodeTexture(model.materials[i].aoTexture, occlusion, ow, oh))
				{
					BakeAmbientOcclusion(diffuse, diffuseWidth, diffuseHeight, occlusion, ow, oh,
						model.materials[i].aoChannel, 0.5f * model.materials[i].aoMultiplier);

					//These pixels are no longer Automation's blocks - pass-through would undo it
					diffuseTinted = true;

					strncat_s(model.materials[i].diffuseNote, "|AO baked", _TRUNCATE);
				}
			}

			//Does the alpha carry a shape, or is the map simply opaque? A handful of
			//pixels below the cutoff is noise; a real cutout darkens a good part of it.
			size_t clear = 0;

			for (size_t p = 3; p < diffuse.size(); p += 4)
			{
				if (diffuse[p] < 128) clear++;
			}

			const size_t pixels = diffuse.size() / 4;

			//AND AN ALPHA THAT ERASES ALMOST EVERYTHING IS NOT A CUTOUT.
			//
			//This test had only a lower bound, so any map whose alpha happened to be mostly
			//dark was read as a stencil and the material was then cut away by it. A shared
			//car's tyres carried an alpha that is 99.8% below the threshold - they were
			//erased outright and the car appeared to have no tyres at all.
			//
			//Nobody authors a cutout that removes the whole surface: there would be nothing
			//left to draw. Measured across the exported fleet, the real ones - a sticker and
			//a decal panel - cut 57% and 48%, while the two faults sit at 97.6% and 99.8%.
			//The bound is 95%, which leaves room for the genuinely lacy cases (a lettering
			//plane can legitimately cut over 90%) and still rejects both.
			diffuseAlphaCuts = clear > pixels / 100 && clear < pixels * 95 / 100;

			if (diffuseAlphaCuts)
			{
				strcpy_s(model.materials[i].maskSource, "diffuse");
				model.materials[i].maskCutPixels = (unsigned int)clear;
				model.materials[i].maskTotalPixels = (unsigned int)(diffuse.size() / 4);
			}
		}

		//GLASS TAKES THE STAMP'S CUT, BUT NEVER ITS OPACITY.
		//
		//Glass used to take no mask at all, because letting one OVERWRITE the alpha turned
		//every window opaque - the stamp reads 0 across a windscreen, which inverts to 255,
		//which is a solid pane. The fault was the overwrite, not the mask: a lens Automation
		//trims with a neighbouring fixture's stamp then came through untrimmed. The Mars LXS
		//has a rectangular indicator lens that its round headlight cuts, and it drew straight
		//across the headlight.
		//
		//So glass reads the stamp like anything else, and the alpha it ends up with is the
		//LOWER of the glass opacity and the stamp - see the bake and the flat path below. Where
		//nothing cuts (every window), the stamp is 255 and changes nothing; where something
		//cuts, the glass is clear. The diffuse-alpha and opacity-map routes stay closed to
		//glass exactly as before.
		{
			float uvMinU = 0, uvMaxU = 0, uvMinV = 0, uvMaxV = 0;

			const bool haveStampUVs = StampUVBounds(model, i, uvMinU, uvMaxU, uvMinV, uvMaxV);

			//Probe every layer in this material's own patch, whatever it ends up using.
			//Every layer, counted inside this material's OWN uv patch, in the enum's
			//order so the report columns line up with A, R, G, B. Kept now that the
			//mapping is known, because it is what would catch it changing.
			if (model.stampTexture && haveStampUVs && model.materials[i].stamped)
			{
				for (int probe = 0; probe < 4; probe++)
				{
					std::vector<unsigned char> probeMask;
					unsigned int pw = 0, ph = 0;

					if (!ReadOpacityMask(model.stampTexture, (AuCarExpPixelChannel)probe,
						1.0f, probeMask, pw, ph))
					{
						continue;
					}

					for (size_t q = 0; q < probeMask.size(); q++)
					{
						probeMask[q] = (unsigned char)(255 - probeMask[q]);
					}

					model.materials[i].stampProbe[probe] = (unsigned int)CountCutInRegion(
						probeMask, pw, ph, uvMinU, uvMaxU, uvMinV, uvMaxV);
				}
			}

			if (haveDiffuse && diffuseAlphaCuts && !model.materials[i].transparent)
			{
				//Nothing more to do: the diffuse texture is used whole, alpha included
				useStamp[i] = 0;
			}
			//A MATERIAL'S OWN OPACITY MAP BEATS THE SHARED STAMP.
			//
			//The stamp is the BODY's cutout layer - the hole through the shell that a
			//fixture sits in - and every material in a patch reads the same one. An opacity
			//map belongs to one material and holds that material's own shape. When both
			//exist the specific one has to win, or a decal built from several coloured
			//layers gets all of its layers cut to the same silhouette and renders as a solid
			//blob in whichever tint wins the depth test.
			//
			//That is exactly what happened to the sponsors: three Aorta layers, red, black
			//and white, each with its own 1024-square map, all three reporting the identical
			//stamp cut count of 122421.
			//
			//Deliberately narrow. Only materials that brought their own map take this route -
			//1 on one car, 3 on another, 0 on a third, which are precisely the blobs that
			//were reported and precisely the car that had none. The 25 to 33 materials per
			//car with no map of their own still take the stamp exactly as before.
			//AND THE INTERIOR IS NOT THE BODY, so the body's holes are not its holes.
			//
			//The stamp cuts the SHELL where a fixture sits through it. An interior part's uv1
			//lands somewhere in that same car-wide layer, and whatever the stamp happens to
			//hold there is a hole in a door skin, not in a seat - so it was carving seats.
			//Reported 2026-09-17: the Z-Performance's seats came out partly see-through, and
			//its suede reads a stamp cut over 13% of its own patch, from a layer describing
			//bodywork it is nowhere near.
			//
			//This also keeps the interior's own uvs, which is the second half of the same
			//trouble - see the normal-map bake - so the grain of the suede and the leather
			//stays the size it was authored at instead of being stretched over the whole car.
			else if (model.materials[i].stamped && model.stampTexture
				&& model.materials[i].opacityTexture == nullptr
				&& model.materials[i].stampChannel >= 0 && model.materials[i].stampChannel < 4
				&& haveStampUVs && !MaterialIsInterior(model, (int)i))
			{
				//Layer 0 is BLUE, then green, red, alpha. The SDK only says a layer
				//lives in "one of the R, G, B or A channels" and never says which.
				//
				//The channels turned out to be CUMULATIVE, and that is what settles the
				//order. Comparing them texel by texel, red sits entirely inside green
				//and green entirely inside blue - 100% containment both times, across
				//9,236, 225,163 and 1,587,662 cut texels. So blue is not one layer's
				//holes, it is every hole in the car; green is what is left after the
				//deepest layer of fixtures has been applied; red is a single oval.
				//
				//The body is the base that everything cuts through, so the body must
				//read the largest mask - and the body reports stamp index 0. Index 0 is
				//therefore blue, and the order runs backwards from the obvious reading.
				//
				//Red-first was the earlier guess, defended by a count of how many
				//materials ended up with a non-empty mask. That measure was blind to
				//whether the mask was the RIGHT one: it left the body cutting 0.2% of
				//itself while small fixtures on layer 2 cut away 99% and vanished.
				const AuCarExpPixelChannel layerChannels[4] =
				{
					AuCarExpPixelChannel_B, AuCarExpPixelChannel_G,
					AuCarExpPixelChannel_R, AuCarExpPixelChannel_A
				};

				haveMask = ReadOpacityMask(model.stampTexture,
					layerChannels[model.materials[i].stampChannel],
					1.0f, mask, maskWidth, maskHeight);

				if (haveMask)
				{
					size_t cut = 0;

					for (size_t p = 0; p < mask.size(); p++)
					{
						mask[p] = (unsigned char)(255 - mask[p]);

						if (mask[p] < 128) cut++;
					}

					//What matters is whether the layer cuts anything in the patch THIS
					//material occupies, not anywhere on the car. The stamp is one texture
					//for the whole vehicle, so a car-wide count says nothing about any one
					//part: the grille took a layer with 9,236 cut pixels in 16.7 million
					//and gave up its own diffuse texture for a hole somewhere else entirely.
					size_t regionArea = 0;

					const size_t local = CountCutInRegion(mask, maskWidth, maskHeight,
						uvMinU, uvMaxU, uvMinV, uvMaxV, &regionArea);

					//A material can have a stamp cutout AND its own diffuse map, and a kn5
					//vertex carries one UV set, so only one of them can come across. The
					//stamp is indexed by UV1 and the map by UV0.
					//
					//Where the stamp barely cuts, the map is worth more. A grille's stamp
					//takes 3.8% of its patch while its diffuse map carries the whole
					//honeycomb - keeping the stamp there costs the pattern and buys almost
					//no hole, which is why every grille came out flat grey. The hole that
					//makes a grille see-through is cut in the BODY behind it anyway, and
					//the body has no diffuse map to lose.
					const bool stampBarelyCuts = regionArea > 0
						&& (float)local < 0.10f * (float)regionArea;

					//ONLY WORTH PREFERRING ONE WHEN WE CANNOT HAVE BOTH.
					//
					//This rule exists because a kn5 vertex carries a single uv set: where the stamp
					//barely cut, the diffuse map was the more valuable of the two and the cut was
					//dropped. That is exactly what hid a headlight behind a grille - the cut there is
					//a small fraction of the grille's patch, so it lost every time.
					//
					//With the bake available the choice is gone: the pattern is rendered into the
					//stamp's own space and the cut rides in its alpha. So a material that CAN bake
					//keeps its mask and takes that path instead.
					const bool canBake = haveDiffuse && diffuseWidth >= 8 && diffuseHeight >= 8;

					const bool preferDiffuse = stampBarelyCuts && !canBake
						&& model.materials[i].diffuseTexture != nullptr;

					model.materials[i].maskCutPixels = (unsigned int)local;
					model.materials[i].maskTotalPixels = (unsigned int)mask.size();

					//A TRIM, NOT A DELETION. On glass the stamp only earns its place by clipping
					//an edge where another fixture sits; a layer that cuts away nearly the whole
					//pane is the wrong layer for it, and the lens is kept whole instead.
					const bool glassOverCut = model.materials[i].transparent && regionArea > 0
						&& (float)local >= 0.90f * (float)regionArea;

					if (local == 0 || preferDiffuse || glassOverCut)
					{
						haveMask = false;
						mask.clear();

						strcpy_s(model.materials[i].maskSource, glassOverCut ? "stampGlassAll"
							: (preferDiffuse && local > 0 ? "stampVsMap" : "stampNA"));
					}
					else
					{
						//The stamp is indexed by the second UV set, so the diffuse map
						//cannot be used alongside it - the two would sample with the wrong
						//coordinates. Colour falls back to the flat tint for these.
						useStamp[i] = 1;
						model.materials[i].useStamp = true;

						strcpy_s(model.materials[i].maskSource, "stamp");

						//Cut the layer down to the patch this material occupies.
						//
						//BeamNG ships the stamp whole because it can: one texture, one
						//copy, every material pointing at it with its own uvs. We cannot,
						//because AC's ksPerPixelAT reads colour and cutout from the SAME
						//texture, so each material's tint gets baked in and the copies
						//stop being identical. Twenty-two materials each carrying their
						//own 4096-square layer is what took the model to 169 MB.
						CropMaskToPatch(mask, maskWidth, maskHeight,
							uvMinU, uvMaxU, uvMinV, uvMaxV,
							model.materials[i].cropU0, model.materials[i].cropV0,
							model.materials[i].cropU1, model.materials[i].cropV1);
					}
				}
			}

			if (!haveMask && !useStamp[i] && !model.materials[i].transparent)
			{
				haveMask = ReadOpacityMask(model.materials[i].opacityTexture,
					model.materials[i].opacityChannel, model.materials[i].opacityMultiplier,
					mask, maskWidth, maskHeight);

				if (haveMask)
				{
					size_t cut = 0;

					for (size_t p = 0; p < mask.size(); p++)
					{
						if (mask[p] < 128) cut++;
					}

					strcpy_s(model.materials[i].maskSource, "opacity");
					model.materials[i].maskCutPixels = (unsigned int)cut;
					model.materials[i].maskTotalPixels = (unsigned int)mask.size();
				}
			}
		}

		//Real colour where the material has a map and is not using the stamp; the flat
		//tint otherwise. The tint is what made a dashboard screen render as a solid yellow
		//panel - it is one colour standing in for a whole texture.
		//Glass never takes its diffuse map, however good a map it has.
		//
		//These maps are greyscale and carry no alpha, so passing one through hands AC a
		//fully opaque texture and throws away BOTH the lens tint and the transparency -
		//which is how every light on the car came out opaque, and how a white reversing
		//light and an amber indicator ended up sharing one texture because their maps were
		//identical. A lens is a flat tint plus an alpha; that is all it needs to be.
		//A LENS WITH A PATTERN MAY KEEP IT.
		//
		//Glass was excluded from its own map wholesale, for the reason above: the maps are
		//greyscale with no alpha, so passing one through made the light opaque and lost the
		//tint. Both halves of that are now answered - the grain pass tints a grey map to the
		//material's colour, and the opacity comes from the tint's top byte rather than a
		//guess - so the only thing still missing was somewhere to put the alpha.
		//
		//Only a map big enough to HOLD a pattern qualifies. Several of these lenses arrive
		//as 2x2, which is a flat colour with delusions, and a flat colour is cheaper and
		//identical as an 8x8 swatch.
		const bool glassPattern = model.materials[i].transparent
			&& haveDiffuse && diffuseWidth >= 8 && diffuseHeight >= 8;

		//A WARNING LAMP KEEPS ITS TINT, NOT ITS MAP. The map is 2x2 and black - see
		//IsTellTaleMaterial - and taking it is what made the lamp unlightable. The tint
		//behind it is white, which is what a colour multiplied into it needs to be.
		const bool useDiffuseTexture = haveDiffuse && !useStamp[i]
			&& !IsTellTaleMaterial(model.materials[i].name)
			&& (!model.materials[i].transparent || glassPattern);

		//THE FLAKE AMOUNT, WHICH RIDES IN THE DIFFUSE'S ALPHA.
		//
		//The pattern is shared by the whole car in car_paint.dds - see BuildFlakePattern - and
		//the diffuse alpha is what lets it through per colour. A flat swatch needs one value
		//for that, and Automation's scale runs to 2, which is where the strongest paint on the
		//reported car sits, so 2 is full. Only paint takes it: the alpha of anything else is
		//its opacity.
		//EVERY PAINT'S ALPHA IS ITS FLAKE, AND THE CHANNEL COUNTS DOWN, NOT UP.
		//
		//The diffuse alpha is the detail map's MASK, and it masks the detail OUT: black lets the
		//whole of it through, white hides it. 255 - what this wrote first, and then wrote again
		//as "full flake" - is the one value that guarantees no flake at all, which is why two
		//exports running looked untouched. The stock fleet says the same thing: of 1954 materials
		//that really use a detail map, 1399 leave the diffuse alpha at zero and only 13 fill it.
		//So the flake amount is the INVERSE - none of it means a mask that hides everything.
		const bool paintSwatch = !model.materials[i].transparent
			&& strcmp(ShadeClassOf(model.materials[i]), "paint") == 0;

		//A WARNING LAMP'S OWN TEXTURE IS WHAT SHOWS WHERE ITS DISPLAY DOES NOT RUN, and that is
		//not only a broken script: Content Manager's custom showroom is its own renderer and
		//runs no CSP display at all, which is where eleven WHITE BOXES came from. White was
		//chosen when the plan was to multiply a colour into it; the colour comes from the
		//canvas now, so the fallback can be the thing that hides instead - near black, which
		//is what these read as on a dark panel, and exactly what Automation itself sends.
		const bool lampSwatch = IsTellTaleMaterial(model.materials[i].name);

		const float flakeAmount = model.materials[i].flake > 2.0f
			? 1.0f : (model.materials[i].flake > 0.0f ? model.materials[i].flake * 0.5f : 0.0f);

		//A PAINT'S SWATCH IS NOW NEUTRAL, because its colour lives in the detail map - see
		//BuildPaintDetail for why, and for the measurements behind it. Mid grey with an empty
		//alpha is what that arrangement needs: the alpha lets the whole detail through, and
		//the grey multiplies to no change against the double-strength detail.
		//A CABIN SWATCH KEEPS ITS COLOUR but takes the same empty alpha, which on MultiMap is the
		//mask that lets the whole of its grain through - see BuildCabinGrain.
		const bool cabinSwatch = !model.materials[i].transparent && CabinGrainOf(model.materials[i]) != 0;
		const unsigned char flakeAlpha = (paintSwatch || cabinSwatch) ? (unsigned char)0 : alpha;

		bool built = false;

		//What the finished diffuse carries its cut in, for the paths that cut through a real
		//map rather than a flat tint. The MultiMap shaders test txNormal, not txDiffuse, so
		//that alpha has to be copied across - see after path 3.
		std::vector<unsigned char> cutCarrier;
		unsigned int cutCarrierW = 0, cutCarrierH = 0;

		//A mask is only usable if it is really there. Every branch below tests this rather
		//than the haveMask flag alone: a first version let the "diffuse plus mask" path run
		//whenever the pass-through path had merely FAILED - which happens for any diffuse
		//map that is not block compressed - and then indexed an empty mask vector. That
		//read off the end of nothing and took Automation down with it during export.
		const bool maskUsable = haveMask && maskWidth > 0 && maskHeight > 0
			&& mask.size() >= (size_t)maskWidth * maskHeight;

		const bool diffuseUsable = useDiffuseTexture && diffuseWidth > 0 && diffuseHeight > 0
			&& diffuse.size() >= (size_t)diffuseWidth * diffuseHeight * 4;

		//0. A patterned lens: the map's colour with the glass opacity written through it.
		//
		//It cannot pass through compressed, because the whole point is to replace an alpha
		//channel the source does not have. Rebuilt uncompressed, which is what the decal
		//path does and for the same reason.
		//
		//CAPPED AT 256 SQUARE. Two of these arrive at 1024, and uncompressed that is four
		//megabytes each against a whole car of eighty - for a smooth moulded pattern that
		//nothing can see at that resolution through a tinted lens. Halved by box filter,
		//which is exact for a power of two and needs no filtering decisions.
		if (glassPattern && diffuseUsable)
		{
			std::vector<unsigned char> lens = diffuse;

			unsigned int lw = diffuseWidth;
			unsigned int lh = diffuseHeight;

			while ((lw > 256 || lh > 256) && lw >= 2 && lh >= 2)
			{
				const unsigned int hw = lw / 2;
				const unsigned int hh = lh / 2;

				std::vector<unsigned char> half((size_t)hw * hh * 4);

				for (unsigned int y = 0; y < hh; y++)
				{
					for (unsigned int x = 0; x < hw; x++)
					{
						for (int c = 0; c < 4; c++)
						{
							const size_t a = (((size_t)y * 2) * lw + x * 2) * 4 + c;
							const size_t b = (((size_t)y * 2) * lw + x * 2 + 1) * 4 + c;
							const size_t d = (((size_t)y * 2 + 1) * lw + x * 2) * 4 + c;
							const size_t e = (((size_t)y * 2 + 1) * lw + x * 2 + 1) * 4 + c;

							half[((size_t)y * hw + x) * 4 + c] = (unsigned char)
								(((unsigned int)lens[a] + lens[b] + lens[d] + lens[e]) / 4);
						}
					}
				}

				lens.swap(half);
				lw = hw;
				lh = hh;
			}

			for (size_t q = 3; q < lens.size(); q += 4)
			{
				lens[q] = alpha;
			}

			built = BuildDdsUncompressed(textures[i], lens, lw, lh);
		}

		//1. The diffuse map used whole. Automation's own compressed blocks go straight
		//   through under a DDS header - no decode, no re-encode, and smaller than the PNG
		//   we used to write. An uncompressed source cannot pass through, so it is rebuilt.
		if (!built && diffuseUsable && !maskUsable)
		{
			//Pass-through copies Automation's blocks untouched, so it is only valid when
			//NOTHING changed the pixels. The lerp was checked here on its own for a long
			//time, and the grain - which tints the map toward the material's colour, and is
			//the whole reason alcantara and anodised metal come out the right colour - was
			//not. A grain-tinted material therefore computed its tint, reported it, and had
			//it silently replaced by Automation's untinted blocks: alcantara reported
			//grain->2B2B2B and shipped as light grey.
			if (model.materials[i].diffuseLerp <= 0.001f && !diffuseTinted)
			{
				built = BuildDdsPassthrough(textures[i], model.materials[i].diffuseTexture);
			}

			if (!built)
			{
				//The drawn weave gets a mip chain; nothing else does. A texture repeating a
				//hundred times per metre aliases into moire arcs without one, and mipping
				//every texture in the car would grow the model by a third for no gain.
				built = strcmp(ShadeClassOf(model.materials[i]), "carbon") == 0
					? BuildDdsMipped(textures[i], diffuse, diffuseWidth, diffuseHeight)
					: BuildDdsImage(textures[i], diffuse, diffuseWidth, diffuseHeight);
			}

			if (built && strcmp(model.materials[i].maskSource, "diffuse") == 0)
			{
				cutCarrier = diffuse;
				cutCarrierW = diffuseWidth;
				cutCarrierH = diffuseHeight;
			}
		}

		//2. The diffuse map with its alpha replaced by a mask. Has to be rebuilt, so it
		//   goes out uncompressed - these are decals and lettering, small enough not to care.
		if (!built && diffuseUsable && maskUsable)
		{
			std::vector<unsigned char> combined = diffuse;

			for (size_t p = 0; p < (size_t)diffuseWidth * diffuseHeight; p++)
			{
				unsigned int mx = (unsigned int)((unsigned long long)(p % diffuseWidth) * maskWidth / diffuseWidth);
				unsigned int my = (unsigned int)((unsigned long long)(p / diffuseWidth) * maskHeight / diffuseHeight);

				if (mx >= maskWidth)  mx = maskWidth - 1;
				if (my >= maskHeight) my = maskHeight - 1;

				const unsigned char m = mask[(size_t)my * maskWidth + mx];

				if (m < combined[p * 4 + 3])
				{
					combined[p * 4 + 3] = m;
				}
			}

			built = BuildDdsImage(textures[i], combined, diffuseWidth, diffuseHeight);

			if (built)
			{
				cutCarrier.swap(combined);
				cutCarrierW = diffuseWidth;
				cutCarrierH = diffuseHeight;
			}
		}

		//2b. A TILED PATTERN AND A CUTOUT AT ONCE, baked into one texture.
		//
		//    The case this exporter could never express: a grille has a honeycomb diffuse in
		//    uv0 AND a stamp cut in uv1, and a kn5 vertex carries one uv set. It used to take
		//    the pattern and drop the cut, which is why a grille ran across a headlight while
		//    the painted frame of the same fixture - no diffuse map, so no contest for the uv
		//    set - was cut correctly.
		//
		//    BeamNG names both maps and a channel to sample each with. We bake instead: render
		//    the tiled pattern into the stamp's own space and carry the cut in its alpha.
		if (!built && maskUsable && haveDiffuse && useStamp[i] && diffuseWidth >= 8)
		{
			std::vector<unsigned char> baked;

			//SIZED FROM THE PATTERN, NOT FIXED.
			//
			//A flat 1024 square left the grille visibly blocky, and the arithmetic says why: its
			//diffuse is 256 wide and its uv0 repeats about ten times across the patch, so holding
			//that detail needs some 2560 texels across - while the vertical axis, where the band
			//is thin, was being given 1024 it had no use for.
			//
			//So each axis gets the diffuse resolution times the number of repeats it actually
			//carries. A wide thin grille comes out wide and thin, which spends the memory where
			//the detail is.
			//Rounded up to a power of two and held between 512 and 2048. The ceiling is a
			//memory limit, not a quality one: these are written uncompressed, so 2048 by 2048
			//is already sixteen megabytes.
			unsigned int bakeW = 512, bakeH = 512;

			StampBakeSize(model, (int)i, diffuseWidth, diffuseHeight, 2048, bakeW, bakeH);

			//THEN SPEND THOSE TEXELS ON THE SHAPE THE PATCH ACTUALLY IS.
			//
			//The sizing above is about DETAIL - how many repeats each axis carries. It says
			//nothing about the patch's proportions in the world, so both axes clamp to 2048 and
			//a patch half as tall as it is wide gets texels half as tall as they are wide. The
			//weave is drawn correctly - the bake interpolates uv0 per texel - but it is sampled
			//through non-square texels, and that is what reads as stretched.
			//
			//THE FULL RATIO, NOT A HALVING. A first attempt halved the shorter axis past 1.4 to
			//1, which is far too coarse: on this car the true figure is 1.48 and halving
			//overshoots to 0.74, trading a stretch one way for a stretch the other. Powers of
			//two simply are not fine enough for this. `BuildDdsMipped` clamps its taps, so an
			//arbitrary size mips safely and there is no reason to round.
			//
			//THE CROP BELONGS IN IT. The bake maps the crop rectangle onto the whole texture, so
			//what matters is metres across the crop, not metres per raw uv unit.
			//
			//It costs nothing - one axis shrinks, so the texture gets smaller.
			//
			//**CARBON ONLY.** Shrinking an axis is only free when the axis had texels to spare, and
			//a grille's did not: the sizing above hands each axis exactly what its repeats need, so
			//squaring the texels took the Beret's grille from its pattern-sized bake down to the
			//256 floor - 256 by 512 for a pattern repeating dozens of times - which is the low
			//resolution that came back alongside the headlight clipping. The grille sizing is the
			//one confirmed in game on 2026-08-28, so everything but carbon keeps it.
			if (strcmp(ShadeClassOf(model.materials[i]), "carbon") == 0)
			{
				const float spanU = (model.materials[i].cropU1 - model.materials[i].cropU0);
				const float spanV = (model.materials[i].cropV1 - model.materials[i].cropV0);

				const float aspect = StampSpaceAspect(model, (int)i)
					* ((spanU > 1e-9f && spanV > 1e-9f) ? (spanU / spanV) : 1.0f);

				//Guarded hard. A material whose uv is degenerate can hand back anything, and a
				//texture 30 times wider than it is tall is worse than an honest square one.
				if (aspect > 1.02f && aspect < 8.0f)
				{
					bakeH = (unsigned int)((float)bakeW / aspect + 0.5f);
				}
				else if (aspect < 1.0f / 1.02f && aspect > 1.0f / 8.0f)
				{
					bakeW = (unsigned int)((float)bakeH * aspect + 0.5f);
				}

				//Even, and never so small that the detail sizing above is thrown away.
				if (bakeW < 256) bakeW = 256;
				if (bakeH < 256) bakeH = 256;

				bakeW &= ~1u;
				bakeH &= ~1u;
			}

			//A LENS BAKE IS CAPPED AT 512. The sizing above follows the pattern's own resolution,
			//and a lens pattern arrives at 1024 - the LXS indicator came out 2048 square,
			//uncompressed, 16.8 MB for each of two small lenses. The unstamped lens path already
			//caps its pattern at 256 for the same reason: a moulded pattern behind a tinted lens
			//has nothing to show at that resolution.
			if (model.materials[i].transparent)
			{
				if (bakeW > 512) bakeW = 512;
				if (bakeH > 512) bakeH = 512;
			}

			if (BakeIntoStampSpace(model, (int)i, diffuse, diffuseWidth, diffuseHeight,
				mask, maskWidth, maskHeight,
				model.materials[i].cropU0, model.materials[i].cropV0,
				model.materials[i].cropU1, model.materials[i].cropV1,
				baked, bakeW, bakeH))
			{
				//A PATTERNED LENS KEEPS ITS GLASS OPACITY. The bake writes the stamp as alpha,
				//which is 255 wherever nothing cuts - a solid lens. The lower of the two is
				//the glass where it is uncut and clear where the stamp trims it.
				if (model.materials[i].transparent)
				{
					const unsigned char glass = model.materials[i].glassAlpha;

					for (size_t q = 3; q < baked.size(); q += 4)
					{
						if (baked[q] > glass) baked[q] = glass;
					}
				}

				//**THE BAKE MUST KEEP THE MIP CHAIN THE WEAVE WAS GIVEN.**
				//
				//Section 1 mips carbon deliberately - a weave repeating a hundred times per
				//metre aliases without one. This path then rebuilt the texture in the stamp's
				//space and shipped it flat, silently undoing that: the body's carbon came out
				//2048 square with `mipMapCount=1` while the unstamped carbon on the same car
				//was a correct 256 with 9 levels.
				//
				//THE SYMPTOM IS NOT SWIRLING, IT IS BRIGHTNESS, which is why it was never
				//traced here. An unmipped weave, minified, averages toward its arithmetic mean
				//instead of resolving its dark valleys - measured on the GR3 the covered texels
				//run 30 to 109 with a mean of 69.5, so at any distance the panel collapses to a
				//flat mid-grey rather than reading as dark cloth with a sheen. The user
				//reported it as "too bright" and it is the same fault the mipmap note warns
				//about, wearing a different face.
				//
				//Only for the classes that are actually tiled. Everything else here is a decal
				//or lettering seen at its own size, and mipping the whole car would grow the
				//model by about a third for no gain - the same trade section 1 makes.
				built = strcmp(ShadeClassOf(model.materials[i]), "carbon") == 0
					? BuildDdsMipped(textures[i], baked, bakeW, bakeH)
					: BuildDdsImage(textures[i], baked, bakeW, bakeH);

				if (built)
				{
					model.materials[i].stampBaked = true;

					cutCarrier.swap(baked);
					cutCarrierW = bakeW;
					cutCarrierH = bakeH;
				}
			}
		}

		//3. A flat colour carrying a cutout. This is every stamp mask, and it is the one
		//   place the format really matters: AC ignores BC1's one-bit alpha here, so the
		//   cutout goes out as BC3, whose alpha is a block of its own.
		if (!built && maskUsable)
		{
			//Discard at Automation's own cutoff so the encoded edge lands where the
			//shader's alphaRef expects it
			float cut = model.materials[i].alphaRef;

			if (!(cut > 0.0f) || cut >= 1.0f)
			{
				cut = 0.5f;
			}

			//Only this path may shrink: the colour here is one flat tint, so nothing but
			//hole edges can be lost. The branches above carry a real diffuse map, where
			//the same treatment would blur the artwork - the wing decal and the interior
			//badge both look like ideal shrink candidates when only their alpha is measured.
			ShrinkMask(mask, maskWidth, maskHeight, 0.02f, 64);

			//Glass takes the midpoint as its cut and keeps its own opacity where uncut. Its
			//alphaRef is near zero, which would treat every partly-cut edge texel as glass.
			const bool glassTrim = model.materials[i].transparent;

			built = BuildDdsBc3Flat(textures[i], model.materials[i].r, model.materials[i].g,
				model.materials[i].b, mask, maskWidth, maskHeight,
				glassTrim ? (unsigned char)128 : (unsigned char)(cut * 255.0f),
				glassTrim ? model.materials[i].glassAlpha : (unsigned char)255);

			//Car paint needs the SAME cutout again, in a normal map's alpha.
			//
			//ksPerPixelMultiMap_AT does not alpha test against txDiffuse - it tests against
			//txNormal. Measured on the Alfa 155's Details_AT, the only stock material of
			//that shader that is alpha tested: its diffuse and its maps texture are 0%
			//transparent while its NORMAL map is 14.3%. Pointing txNormal at a flat opaque
			//placeholder therefore meant nothing was ever cut.
			//
			//RGB 128,128,255 is a normal pointing straight out of the surface, so the map
			//perturbs nothing and exists purely to carry the alpha.
			if (UsesMultiMap(model.materials[i]))
			{
				//THE RELIEF CANNOT BE BAKED INTO THE STAMP, AND THIS RECORDS WHY.
				//
				//A flat 128,128,255 here is not decoration: ksPerPixelMultiMap_AT alpha
				//tests against txNormal, so this texture IS the cutout. It also means a
				//stamped material's own normal map never reaches AC, and a scratched metal
				//body therefore renders smooth.
				//
				//Baking the real normal map into stamp space was tried and reverted. It
				//fails twice over:
				//
				//  BakeIntoStampSpace leaves every texel outside the mesh's uv footprint at
				//  ZERO. Black is a nonsense normal and alpha 0 is CUT, so on a material
				//  with sparse coverage - one measured 4.97 mean red, 9.01 mean alpha -
				//  almost the whole surface was deleted. That is what made lettering vanish
				//  on a car that had been fine.
				//
				//  And even filled correctly it cannot work, because relief TILES. The
				//  brushed steel repeats 2.8 times a metre over a 5.6 m body - about 15
				//  repeats - so holding its 512 pixel pattern in a stamp atlas needs on the
				//  order of 7700 texels. At 1024 it is undersampled sevenfold and point
				//  sampled, which is precisely the moire it came out as.
				//
				//The cutout is per-surface and the relief tiles; one texture with one uv set
				//cannot carry both. Whatever fixes this has to separate them - the non
				//MultiMap shaders alpha test against txDiffuse instead, which would leave
				//txNormal free to tile, and that is the thread to pull next.
				BuildDdsBc3Flat(paintNormals[i], 128, 128, 255, mask, maskWidth, maskHeight,
					(unsigned char)(cut * 255.0f));

				//And now the diffuse can shrink to nothing.
				//
				//The MultiMap shaders alpha test against txNormal, so once the cutout is in
				//the normal map the diffuse carries no information but a flat tint - and a
				//flat tint does not need to be 2048 square. Any uv lands on the same colour.
				//
				//Without this, paint materials ship the same mask TWICE at full size, which
				//is what took the model from 61 MB to 87. This makes them cheaper than they
				//were before the MultiMap shader arrived, not merely no worse.
				std::vector<unsigned char> swatch((size_t)8 * 8 * 4);

				for (size_t q = 0; q < 64; q++)
				{
					swatch[q * 4 + 0] = paintSwatch ? 127 : (lampSwatch ? 10 : model.materials[i].r);
					swatch[q * 4 + 1] = paintSwatch ? 127 : (lampSwatch ? 10 : model.materials[i].g);
					swatch[q * 4 + 2] = paintSwatch ? 127 : (lampSwatch ? 12 : model.materials[i].b);
					swatch[q * 4 + 3] = flakeAlpha;
				}

				std::vector<unsigned char> flat;

				if (!paintNormals[i].empty() && BuildDdsUncompressed(flat, swatch, 8, 8))
				{
					textures[i].swap(flat);
				}
			}
		}

		//3b. THE SAME CUT AGAIN FOR A MULTIMAP MATERIAL THAT KEPT ITS OWN MAP.
		//
		//    Path 3 writes the cutout into txNormal because ksPerPixelMultiMap_AT tests there
		//    and nowhere else. Paths 1, 2 and 2b cut through a real diffuse map instead, and
		//    wrote the cut only into that map's alpha - so a textured metal grille or a baked
		//    carbon panel went out on the MultiMap shader with a flat normal and nothing cut,
		//    the same fault the CarPaint_Grille note describes, reached by another road.
		//
		//    The carrier is sampled with the diffuse's own uvs, so a flat normal at the same
		//    size with its alpha copied across lines up texel for texel. Thresholded at the
		//    material's cutoff, which is what the shader would have done to the diffuse alpha.
		if (built && !cutCarrier.empty() && paintNormals[i].empty()
			&& UsesMultiMap(model.materials[i]) && !model.materials[i].transparent
			&& model.materials[i].alphaTest)
		{
			float cut = model.materials[i].alphaRef;

			if (!(cut > 0.0f) || cut >= 1.0f)
			{
				cut = 0.5f;
			}

			std::vector<unsigned char> carried((size_t)cutCarrierW * cutCarrierH);

			for (size_t q = 0; q < carried.size() && q * 4 + 3 < cutCarrier.size(); q++)
			{
				carried[q] = cutCarrier[q * 4 + 3];
			}

			BuildDdsBc3Flat(paintNormals[i], 128, 128, 255, carried, cutCarrierW, cutCarrierH,
				(unsigned char)(cut * 255.0f));
		}

		//4. A flat colour and nothing else - an 8x8 swatch.
		if (!built)
		{
			std::vector<unsigned char> flat((size_t)8 * 8 * 4);

			for (size_t p = 0; p < (size_t)8 * 8; p++)
			{
				flat[p * 4 + 0] = paintSwatch ? 127 : (lampSwatch ? 10 : model.materials[i].r);
				flat[p * 4 + 1] = paintSwatch ? 127 : (lampSwatch ? 10 : model.materials[i].g);
				flat[p * 4 + 2] = paintSwatch ? 127 : (lampSwatch ? 12 : model.materials[i].b);
				flat[p * 4 + 3] = flakeAlpha;
			}

			built = BuildDdsUncompressed(textures[i], flat, 8, 8);
		}

		if (built)
		{
			textureCount++;
		}
	}

	//Materials that produced byte-identical textures share one copy.
	//
	//Thirty-three materials took their mask from the same 4096x4096 stamp layer and each
	//got its own copy of it, which is nearly all of an 18.8 MB model file. Comparing the
	//encoded bytes catches that without having to reason about where a texture came from.
	//
	//PAINT WILL ONLY SHARE WITH PAINT, though, and that is not about size.
	//
	//Content Manager's paint shop recolours a car by REWRITING A TEXTURE, so any material
	//sharing that texture is repainted too - and if one of them alpha tests against it, the
	//rewrite punches holes in it. That is not hypothetical: the black swatch was shared by
	//four paint materials and four others including BlackVinyl on ksPerPixelAT, and the white
	//one by WhiteVinyl the same way. Moving the Flakes slider cut pieces out of the vinyl.
	//
	//A flat swatch is 384 bytes, so keeping paint on its own costs nothing worth counting.
	//
	//ShadeClassOf is called rather than reading Material::shadeClass, which is not filled in
	//until the materials are serialised a few hundred lines below this - at THIS point every
	//one of them still says "default" and the test would never separate anything.
	std::vector<int> textureOwner(model.materials.size(), -1);

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (textures[i].empty())
		{
			continue;
		}

		textureOwner[i] = (int)i;

		const int shopI = ShopClassOf(model.materials[i]);

		for (size_t j = 0; j < i; j++)
		{
			//Paint may only share with paint, metal only with metal, and neither with
			//anything else. Measured before doing it: every texture involved is a 384 byte
			//flat swatch, because these are all MultiMap materials and MultiMap alpha tests
			//against txNormal - so their diffuse never carries a cutout and separating them
			//duplicates nothing that matters. On the test car it cost 384 bytes.
			if (shopI != ShopClassOf(model.materials[j]))
			{
				continue;
			}

			//AND A PAINT ONLY SHARES WITH ITS OWN COLOUR. Every paint swatch is the same
			//neutral grey now, so comparing the bytes alone would merge a red car's body
			//with its black roof - and the owner is what each group's maps AND its detail
			//map, which is where the colour actually is, are written per.
			if (shopI != 0
				&& (IsFibrePaint(model.materials[i]) != IsFibrePaint(model.materials[j])
					|| model.materials[i].r != model.materials[j].r
					|| model.materials[i].g != model.materials[j].g
					|| model.materials[i].b != model.materials[j].b
					|| model.materials[i].flake != model.materials[j].flake))
			{
				continue;
			}

			if (textureOwner[j] == (int)j && textures[j] == textures[i])
			{
				textureOwner[i] = (int)j;
				textures[i].clear();
				break;
			}
		}
	}

	//Normal maps, kept in their own list so the diffuse indexing above is untouched.
	//
	//These go out as Automation stored them: AC reads the same DXT formats, so wrapping the
	//blocks in a DDS header costs nothing and loses nothing, where decoding and re-encoding
	//would soften exactly the fine detail a normal map exists for. Anything that cannot be
	//wrapped is decoded to plain pixels, and anything that cannot be read at all is dropped
	//and the material keeps its ordinary shader.
	std::vector<std::vector<unsigned char> > normals(model.materials.size());
	//THE CARBON WEAVE, decoded and deduplicated exactly as the normal maps are. One weave is
	//shared by every carbon material on the car, so sharing by pointer keeps it to one copy.
	std::vector<std::vector<unsigned char> > weaves(model.materials.size());
	std::vector<int> weaveOwner(model.materials.size(), -1);

	std::vector<int> normalOwner(model.materials.size(), -1);

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (!model.materials[i].normalTexture)
		{
			continue;
		}

		//A STAMPED MATERIAL'S NORMAL MAP HAS TO BE BAKED TOO, or its pattern is destroyed.
		//
		//A kn5 vertex carries one uv set, and a material that takes the stamp cutout ships the
		//STAMP's - which spans the whole car. Everything the material samples then samples in
		//that space, and a normal map that tiles was authored for the other one. Measured on a
		//shared car: its carbon panels carry Automation's weave as a normal map repeating every
		//1 cm, and the mesh went out with uvs repeating every 3 to 6 METRES. That is a weave
		//stretched three hundred times, which is the smeared, washed-out surface reported on
		//2026-09-17 - on the carbon, and on the suede and leather of the same car's interior,
		//8 of its 23 stamped materials in all.
		//
		//The diffuse has been baked into stamp space since the grille was fixed; this is the
		//same operation on the other map, at the same sizes, so the two line up texel for texel.
		//Its alpha is not the cut - ksPerPixelAT tests the diffuse's, and where the shader tests
		//the normal's instead that is written by the paint-normal path - so a solid mask goes in.
		if (useStamp[i])
		{
			std::vector<unsigned char> pattern;
			unsigned int pw = 0, ph = 0;

			if (DecodeTexture(model.materials[i].normalTexture, pattern, pw, ph))
			{
				//At Automation's own strength - see ScaleNormalRelief
				if (fabsf(model.materials[i].normalStrength - 1.0f) > 0.01f)
				{
					ScaleNormalRelief(pattern, model.materials[i].normalStrength);
				}

				unsigned int bakeW = 512, bakeH = 512;

				//1024 rather than the diffuse's 2048: relief is lower contrast than colour, and
				//these used to ship uncompressed; the ceiling still keeps a car of them affordable.
				StampBakeSize(model, (int)i, pw, ph, 1024, bakeW, bakeH);

				const std::vector<unsigned char> solid(4, 255);
				std::vector<unsigned char> baked;

				if (BakeIntoStampSpace(model, (int)i, pattern, pw, ph, solid, 1, 1,
					model.materials[i].cropU0, model.materials[i].cropV0,
					model.materials[i].cropU1, model.materials[i].cropV1,
					baked, bakeW, bakeH)
					&& BuildDdsImage(normals[i], baked, bakeW, bakeH))
				{
					//Its own copy, because the bake is in this material's own patch
					normalOwner[i] = (int)i;
					model.materials[i].normalBaked = true;
					continue;
				}
			}
		}

		//Shared by pointer: one normal map is used by many materials
		bool shared = false;

		for (size_t j = 0; j < i; j++)
		{
			//One map at two strengths is two maps
			if (normalOwner[j] == (int)j
				&& model.materials[j].normalTexture == model.materials[i].normalTexture
				&& fabsf(model.materials[j].normalStrength - model.materials[i].normalStrength) < 1e-4f)
			{
				normalOwner[i] = (int)j;
				shared = true;
				break;
			}
		}

		if (shared)
		{
			continue;
		}

		//STRAIGHT THROUGH ONLY AT FULL STRENGTH. Anything weaker has to be decoded to be
		//weakened - see ScaleNormalRelief.
		const bool fullStrength = fabsf(model.materials[i].normalStrength - 1.0f) <= 0.01f;

		if (fullStrength && BuildDdsPassthrough(normals[i], model.materials[i].normalTexture))
		{
			normalOwner[i] = (int)i;
			continue;
		}

		std::vector<unsigned char> pixels;
		unsigned int nw = 0, nh = 0;

		if (DecodeTexture(model.materials[i].normalTexture, pixels, nw, nh))
		{
			//512 is plenty for surface relief and keeps a dozen of these to a few megabytes
			CapImage(pixels, nw, nh, 512);

			if (!fullStrength)
			{
				ScaleNormalRelief(pixels, model.materials[i].normalStrength);
			}

			if (BuildDdsImage(normals[i], pixels, nw, nh))
			{
				normalOwner[i] = (int)i;
			}
		}
		else
		{
			normals[i].clear();
		}
	}

	textureCount = 0;

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		//Carbon draws its own weave into the colour now, so Automation's is not written
		//at all - it would be a megabyte of texture nothing samples.
		if (!model.materials[i].weaveTexture
			|| strcmp(ShadeClassOf(model.materials[i]), "carbon") == 0)
		{
			continue;
		}

		bool shared = false;

		for (size_t j = 0; j < i; j++)
		{
			if (weaveOwner[j] == (int)j
				&& model.materials[j].weaveTexture == model.materials[i].weaveTexture)
			{
				weaveOwner[i] = (int)j;
				shared = true;
				break;
			}
		}

		if (shared)
		{
			continue;
		}

		if (BuildDdsPassthrough(weaves[i], model.materials[i].weaveTexture))
		{
			weaveOwner[i] = (int)i;
			continue;
		}

		std::vector<unsigned char> pixels;
		unsigned int ww = 0, wh = 0;

		if (DecodeTexture(model.materials[i].weaveTexture, pixels, ww, wh))
		{
			//A weave is tiled a thousand times over, so it is never seen at anything like
			//its own resolution. 512 is already generous.
			CapImage(pixels, ww, wh, 512);

			if (BuildDdsUncompressed(weaves[i], pixels, ww, wh))
			{
				weaveOwner[i] = (int)i;
			}
		}
		else
		{
			weaves[i].clear();
		}
	}

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		//Handed back to the manager, which cannot see this array but needs to know which
		//materials share a texture - see AuExpManager::WritePaintShop
		model.materials[i].textureIndex = textureOwner[i];

		if (textureOwner[i] == (int)i)
		{
			textureCount++;
		}

		if (normalOwner[i] == (int)i)
		{
			textureCount++;
		}

		if (weaveOwner[i] == (int)i)
		{
			textureCount++;
		}
	}

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (!paintNormals[i].empty())
		{
			textureCount++;
		}
	}

	//The MultiMap stand-ins are always written, so they always count
	//ONE MAPS TEXTURE PER PAINT COLOUR, so Content Manager's paint shop has somewhere to put
	//the Flakes and Gloss it offers.
	//
	//Those sliders write into the entry's mapsTexture. With every paint material pointing at
	//one shared ac_maps_paint.dds there was nowhere to write that would not have flaked every
	//colour on the car at once, so the sliders did nothing - the entries carried no
	//mapsTexture at all.
	//
	//Keyed on textureOwner, the same grouping the paint shop entries use, so a colour and its
	//maps texture are the same set of materials. Four texels each; the cost is nothing.
	std::vector<int> paintMapsOwner;
	std::vector<int> paintMapsClass;

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (textureOwner[i] < 0
			|| model.materials[i].transparent
			|| model.materials[i].brakeDisc
			|| !UsesMultiMap(model.materials[i])
			|| ShopClassOf(model.materials[i]) == 0)
		{
			continue;
		}

		bool known = false;

		for (size_t k = 0; k < paintMapsOwner.size() && !known; k++)
		{
			known = paintMapsOwner[k] == textureOwner[i];
		}

		if (!known)
		{
			paintMapsOwner.push_back(textureOwner[i]);
			paintMapsClass.push_back(ShopClassOf(model.materials[i]));
		}
	}

	//EACH PAINT'S OWN DETAIL MAP, which is where its colour and its flake now live.
	//
	//One per paint group - the same grouping the maps textures use, so a car offers the same
	//list in the paint shop as it did before. The BIGGEST of them keeps the plain name
	//`car_paint.dds`, because Content Manager's LOD generator identifies a car's paint by
	//`texture:car_paint.dds` and merges everything else as black at LOD D; the rest are
	//numbered. Biggest is measured in triangles rather than assumed to be the first material.
	//
	//BUILT HERE, NOT AT THE WRITE. The texture count goes out before the textures do, so a map
	//that failed to build after being counted would leave every node in the file read at the
	//wrong offset. Building them first means the count is of what there actually is.
	std::vector<int> paintDetailOwner;
	std::vector<std::vector<unsigned char> > paintDetailBlob;
	std::vector<std::string> paintDetailName;

	for (size_t k = 0; k < paintMapsOwner.size(); k++)
	{
		if (paintMapsClass[k] != 1)
		{
			continue;
		}

		const int owner = paintMapsOwner[k];

		const float amount = model.materials[owner].flake > 2.0f
			? 1.0f : (model.materials[owner].flake > 0.0f
				? model.materials[owner].flake * 0.5f : 0.0f);

		std::vector<unsigned char> detail;

		if (IsFibrePaint(model.materials[owner]))
		{
			BuildFibreDetail(detail, 256, model.materials[owner].r, model.materials[owner].g,
				model.materials[owner].b);
		}
		else
		{
			//A METALLIC PAINT IS DARKER THAN ITS BASE COLOUR.
			//
			//Automation's paint is PBR: a base colour and a metalness. A metal has almost no
			//diffuse of its own - its look is tinted reflection - so a WHITE base at 0.98
			//metallic renders as satin silver there, and came out plain white here, where the
			//base went straight in as the colour (reported 2026-12-01 on the Z-Line).
			//
			//Kunos paints silver as a mid-grey colour under strong reflections: two of their
			//silver liveries measure 168-176 of 255, about two thirds of white. So the colour is
			//scaled by 1 - 0.33 x metallic: white at 0.98 lands at 172, a non-metallic paint is
			//untouched, and metallic colours darken by the same proportion.
			float metal = model.materials[owner].autoMetal;
			metal = metal < 0.0f ? 0.0f : (metal > 1.0f ? 1.0f : metal);

			const float keep = 1.0f - 0.33f * metal;

			BuildPaintDetail(detail, 256,
				(unsigned char)(model.materials[owner].r * keep + 0.5f),
				(unsigned char)(model.materials[owner].g * keep + 0.5f),
				(unsigned char)(model.materials[owner].b * keep + 0.5f), amount);
		}

		std::vector<unsigned char> dds;

		if (!BuildDdsMipped(dds, detail, 256, 256))
		{
			continue;
		}

		paintDetailOwner.push_back(owner);
		paintDetailBlob.push_back(dds);
		paintDetailName.push_back(std::string());
	}

	int canonicalPaint = -1;

	{
		std::vector<unsigned int> area(model.materials.size(), 0u);

		for (size_t q = 0; q < model.parts.size(); q++)
		{
			const int m = model.parts[q].material;

			if (m >= 0 && (size_t)m < model.materials.size() && textureOwner[m] >= 0)
			{
				area[textureOwner[m]] += (unsigned int)(model.parts[q].indices.size() / 3);
			}
		}

		unsigned int best = 0;

		for (size_t k = 0; k < paintDetailOwner.size(); k++)
		{
			//A carbon paint is not the car's paint, however much of it there is - the
			//Z-Performance carries twenty square metres of it, more than its body colour
			if (IsFibrePaint(model.materials[paintDetailOwner[k]]))
			{
				continue;
			}

			if (canonicalPaint < 0 || area[paintDetailOwner[k]] > best)
			{
				best = area[paintDetailOwner[k]];
				canonicalPaint = paintDetailOwner[k];
			}
		}
	}

	//Named, and every material in the group told what its colour is called - the paint shop
	//entry is written from the material rather than from this list
	for (size_t k = 0; k < paintDetailOwner.size(); k++)
	{
		char name[64];

		if (paintDetailOwner[k] == canonicalPaint)
		{
			strcpy_s(name, "car_paint.dds");
		}
		else
		{
			sprintf_s(name, "car_paint_%d.dds", paintDetailOwner[k]);
		}

		paintDetailName[k] = name;

		for (size_t m = 0; m < model.materials.size(); m++)
		{
			if (textureOwner[m] == paintDetailOwner[k])
			{
				strncpy_s(model.materials[m].detailTexture, name, _TRUNCATE);
			}
		}
	}

	//THE CABIN'S GRAINS, one texture per kind the car actually uses - see BuildCabinGrain
	std::vector<std::vector<unsigned char> > cabinGrainBlob(4);

	for (size_t m = 0; m < model.materials.size(); m++)
	{
		const int kind = CabinGrainOf(model.materials[m]);

		if (kind == 0 || model.materials[m].transparent)
		{
			continue;
		}

		if (cabinGrainBlob[kind].empty())
		{
			std::vector<unsigned char> grain;
			BuildCabinGrain(grain, 256, kind);

			if (!BuildDdsMipped(cabinGrainBlob[kind], grain, 256, 256))
			{
				cabinGrainBlob[kind].clear();
			}
		}

		if (!cabinGrainBlob[kind].empty())
		{
			strncpy_s(model.materials[m].detailTexture, CABIN_GRAIN_NAMES[kind], _TRUNCATE);
		}
	}

	int cabinGrainCount = 0;

	for (int k = 1; k <= 3; k++)
	{
		cabinGrainCount += cabinGrainBlob[k].empty() ? 0 : 1;
	}

	//THE WARNING LAMPS' SYMBOLS, one sheet for the whole dash - see BuildTellTaleAtlas
	std::vector<unsigned char> tellTaleDds;

	{
		std::vector<unsigned char> atlas;

		if (BuildTellTaleAtlas(atlas, 512, model) > 0)
		{
			if (!BuildDdsMipped(tellTaleDds, atlas, 512, 512))
			{
				tellTaleDds.clear();
			}
		}
	}

	//The placeholder of that name is not written when a paint group has taken it
	textureCount += PLACEHOLDER_COUNT + (int)paintMapsOwner.size() + (int)paintDetailOwner.size()
		- (canonicalPaint >= 0 ? 1 : 0) + (tellTaleDds.empty() ? 0 : 1) + cabinGrainCount;

	out.Int(textureCount);

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (textureOwner[i] != (int)i)
		{
			continue;
		}

		char textureName[64];
		sprintf_s(textureName, "mat_%u.dds", (unsigned int)i);

		out.Int(1);
		out.String(textureName);
		out.Int((int)textures[i].size());
		out.RawBytes(textures[i].data(), textures[i].size());
	}

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (normalOwner[i] != (int)i)
		{
			continue;
		}

		char normalName[64];
		sprintf_s(normalName, "nm_%u.dds", (unsigned int)i);

		out.Int(1);
		out.String(normalName);
		out.Int((int)normals[i].size());
		out.RawBytes(normals[i].data(), normals[i].size());
	}

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (weaveOwner[i] != (int)i)
		{
			continue;
		}

		char weaveName[64];
		sprintf_s(weaveName, "wv_%u.dds", (unsigned int)i);

		out.Int(1);
		out.String(weaveName);
		out.Int((int)weaves[i].size());
		out.RawBytes(weaves[i].data(), weaves[i].size());
	}

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		if (paintNormals[i].empty())
		{
			continue;
		}

		char paintNormalName[64];
		sprintf_s(paintNormalName, "pnm_%u.dds", (unsigned int)i);

		out.Int(1);
		out.String(paintNormalName);
		out.Int((int)paintNormals[i].size());
		out.RawBytes(paintNormals[i].data(), paintNormals[i].size());
	}

	//Flat 4x4 stand-ins for the MultiMap slots Automation gives us no texture for.
	//
	//Leaving a slot out is not an option - every one of the 349 MultiMap materials across
	//the stock cars carries all four - but a placeholder plainly is: the alfa points its
	//txMaps at a 4x4 DXT1 called NULL.dds. These are the same idea.
	//
	//txMaps is NOT one value for everything, which is what it was. Averaging the stock
	//cars' own maps per material class, over 45 cars:
	//
	//    rim     R 199  G 202  B  99
	//    paint   R 111  G 255  B 100
	//    carbon  R 109  G 255  B  87
	//
	//and what we had been writing for all three was R 14, G 255, B 137 - taken off a single
	//car and wrong by a factor of eight in red. Red is the specular mask, so a value of 14
	//was quietly multiplying the specular of every MultiMap surface on the car down to
	//nothing: paint that looked like clay, metal that looked like grey paint, and carbon
	//with no sheen, all from one number.
	//
	//Note none of the stock maps carry alpha - rim_map.dds is a 24bpp DDS - so nothing here
	//is gating anything on an alpha channel.
	{
		std::vector<unsigned char> pixels((size_t)4 * 4 * 4);

		struct Placeholder { const char* name; unsigned char r, g, b, a; };

		const Placeholder placeholders[PLACEHOLDER_COUNT] =
		{
			//RE-MEASURED 2026-09-22, PROPERLY. The old 111 / 255 / 100 came from the handful of
			//paint maps a DXT-only reader could decode; five sixths of Kunos' are 24-bit raw
			//and were silently skipped. Over all 125 paint materials on MultiMap across the
			//ks_* cars, decoding every format they ship, the medians are 128 / 255 / 128 -
			//red 15% and blue 28% above what we were writing, and red is the specular mask.
			//(Only 4 of the 125 are flat; the rest are painted per panel, which nothing here
			//can know. The median is the best a generated car can do.)
			{ "ac_maps_paint.dds", 128, 255, 128, 255 },   //txMaps: paint and everything unclassed
			{ "ac_maps_carbon.dds", 109, 255, 87, 255 },   //txMaps: carbon weave
			{ "ac_maps_metal.dds", 199, 202, 99, 255 },    //txMaps: rims, chrome, bare metal
			//txMaps for the cabin: the median of 66 Kunos cabin maps decoded, 84 / 255 / 85
			{ "ac_maps_cabin.dds", 84, 255, 85, 255 },
			{ "ac_nm_flat.dds", 128, 128, 255, 255 },      //txNormal: a normal pointing straight out
			//txDetail is a MULTIPLIER, and the stock ones sit near white - the audi's
			//scratches.dds runs 214 to 255. Mid grey here would have halved the brightness
			//of anything that ever switched useDetail on.
			{ "ac_detail_flat.dds", 255, 255, 255, 255 },
			//txDetail FOR PAINT, and the reason Content Manager's Flakes slider does
			//something. The flake pattern does NOT live in this texture: Kunos's
			//metal_detail.dds is 128x128 of ONE colour, checked texel by texel. It lives in
			//the paint DIFFUSE'S ALPHA - the paint shop's own shader is
			//
			//    return float4(gColor.rgb, ... flakes ...);
			//
			//colour into rgb, flake noise into alpha, which is why the car's own paint
			//texture is A8L8 on the stock cars: luminance plus a channel that is not
			//transparency. The slider was writing that alpha correctly all along and
			//useDetail=0 meant the shader never looked at it.
			//
			//MEASURED AGAIN 2026-09-01, AND THE FIRST MEASUREMENT WAS WRONG. The old value
			//was 157,3,4 - read as RGBA from something that is not RGBA - and a detail
			//texture that is dark red multiplies dark red over every painted panel. A blue
			//car came out of the paint shop scarlet with blue speckles, the speckles being
			//the only part bright enough to survive it.
			//
			//A detail overlay is NEUTRAL AT MID GREY: it multiplies to no change at 127 and
			//tints everything otherwise. Kunos's own metal_detail decodes to a mean of
			//exactly #7F7F7F with alpha 86 (measured off the abarth's, DXT5 decoded rather
			//than eyeballed), which is that neutral and nothing more. The alpha was near
			//enough right all along; it is the colour that was never grey.
			//
			//The note below about A8L8 was the reasoning that produced the wrong triple -
			//metal_detail is DXT5, so there was never a luminance channel to sample.
			//
			//AND IT IS CALLED car_paint.dds ON PURPOSE. Content Manager's LOD generator
			//identifies a car's paint with the rule
			//
			//    $CarPaint = shader:*_damage_dirt, texture:car_paint.dds
			//
			//and at LOD D it does "mergeAsBlack: !$CarPaint" - EVERYTHING that is not paint
			//is merged as black. Match nothing and the whole car is not-paint, which is
			//exactly why LOD D came out as a solid black shape. Our paint is on
			//ksPerPixelMultiMap_AT, so the shader half of that rule can never match; the
			//texture half can, and this is the only texture that paint and nothing else
			//uses. Naming it what CM already looks for means the generator gets it right
			//with nothing typed into the dialog.
			//
			//(ac_maps_paint.dds used to be the intended handle for this, but it stopped
			//identifying paint when each paint colour got its own pmaps_N.dds for the
			//paint shop - the shared one is now only on unclassed materials.)
			{ "car_paint.dds", 127, 127, 127, 86 },
			//txGlow: the colour a rotor goes when it is hot. Kunos ship a ring - bright at
			//the swept band, dark at the hat and the rim - but that only works if the disc's
			//UVs are a centred circle, and Automation's are whatever the artist left. A flat
			//ramp colour glows the whole rotor evenly, which cannot land in the wrong place.
			//Red with a little green, matching the mean of the abarth's Brake_Disk_warm.
			{ "ac_brake_glow.dds", 255, 60, 0 }
		};

		for (int k = 0; k < PLACEHOLDER_COUNT; k++)
		{
			//car_paint.dds IS NOT FLAT ANY MORE: it carries the flake pattern, mipped so it
			//averages out with distance instead of crawling. Everything else here is a
			//stand-in for a slot Automation gives us nothing for, and stays four texels.
			if (strcmp(placeholders[k].name, "car_paint.dds") == 0)
			{
				//A paint group writes this name itself now, with its own colour in it
				if (canonicalPaint >= 0)
				{
					continue;
				}

				std::vector<unsigned char> flake;
				BuildFlakePattern(flake, 256);

				std::vector<unsigned char> dds;

				if (BuildDdsMipped(dds, flake, 256, 256))
				{
					out.Int(1);
					out.String(placeholders[k].name);
					out.Int((int)dds.size());
					out.RawBytes(dds.data(), dds.size());
					continue;
				}
			}

			for (size_t q = 0; q < 16; q++)
			{
				pixels[q * 4 + 0] = placeholders[k].r;
				pixels[q * 4 + 1] = placeholders[k].g;
				pixels[q * 4 + 2] = placeholders[k].b;
				pixels[q * 4 + 3] = placeholders[k].a;
			}

			std::vector<unsigned char> dds;

			if (BuildDdsUncompressed(dds, pixels, 4, 4))
			{
				out.Int(1);
				out.String(placeholders[k].name);
				out.Int((int)dds.size());
				out.RawBytes(dds.data(), dds.size());
			}
		}

		//A copy of the paint maps for each colour - same values, its own name
		for (size_t k = 0; k < paintMapsOwner.size(); k++)
		{
			//The measured values for the class - paint R111 G255 B100, rims and bare metal
			//R199 G202 B99. Red is the specular mask, so these are not interchangeable.
			const bool metalMaps = paintMapsClass[k] == 2;

			for (size_t q = 0; q < 16; q++)
			{
				pixels[q * 4 + 0] = metalMaps ? 199 : 111;
				pixels[q * 4 + 1] = metalMaps ? 202 : 255;
				pixels[q * 4 + 2] = metalMaps ? 99 : 100;
				pixels[q * 4 + 3] = 255;
			}

			std::vector<unsigned char> dds;

			if (BuildDdsUncompressed(dds, pixels, 4, 4))
			{
				char name[64];
				sprintf_s(name, "pmaps_%d.dds", paintMapsOwner[k]);

				out.Int(1);
				out.String(name);
				out.Int((int)dds.size());
				out.RawBytes(dds.data(), dds.size());
			}
		}

		if (!tellTaleDds.empty())
		{
			out.Int(1);
			out.String("telltales.dds");
			out.Int((int)tellTaleDds.size());
			out.RawBytes(tellTaleDds.data(), tellTaleDds.size());
		}

		//AND EACH PAINT'S DETAIL MAP: its colour, tiled, with its flake in the alpha. Built
		//above, where the count that precedes them was taken from.
		for (size_t k = 0; k < paintDetailBlob.size(); k++)
		{
			out.Int(1);
			out.String(paintDetailName[k].c_str());
			out.Int((int)paintDetailBlob[k].size());
			out.RawBytes(paintDetailBlob[k].data(), paintDetailBlob[k].size());
		}

		//AND THE CABIN'S GRAINS, counted above in cabinGrainCount
		for (int k = 1; k <= 3; k++)
		{
			if (!cabinGrainBlob[k].empty())
			{
				out.Int(1);
				out.String(CABIN_GRAIN_NAMES[k]);
				out.Int((int)cabinGrainBlob[k].size());
				out.RawBytes(cabinGrainBlob[k].data(), cabinGrainBlob[k].size());
			}
		}
	}

	//HOW OFTEN A CARBON PAINT'S WEAVE REPEATS, PER UNIT OF THE UVS IT IS WRITTEN WITH.
	//
	//Automation projects the fibre paint's weave in WORLD space, so its uvs say nothing about
	//the weave's size - and most of the tester's carbon was stamped, which writes the stamp's
	//own uvs, whole-car space cropped to the material's patch: 0.05 to 0.13 units per metre on
	//the Z-Performance, against 113 on the one fibre material that was not stamped. A single
	//tiling could not suit both, and a weave baked into stamp space at a centimetre a repeat is
	//only mush.
	//
	//So each material gets its own: the weave's real repeat - 87.5 per metre, the scale
	//BuildCarbonWeave was matched to against Automation's own carbon - divided by how many uv
	//units a metre of THIS material spans, measured on the uvs exactly as the meshes below write
	//them. The detail slot then tiles it, which is what that slot exists for.
	std::vector<float> detailRepeat(model.materials.size(), 35.0f);

	{
		std::vector<double> area(model.materials.size(), 0.0), weighted(model.materials.size(), 0.0);

		for (size_t q = 0; q < model.parts.size(); q++)
		{
			const int m = model.parts[q].material;

			if (m < 0 || (size_t)m >= model.materials.size()
				|| (!IsFibrePaint(model.materials[m]) && CabinGrainOf(model.materials[m]) == 0))
			{
				continue;
			}

			const AuExpKn5::Material& mat = model.materials[m];
			const bool second = useStamp[m] != 0 && !model.parts[q].uvLocked;
			const float spanU = (mat.cropU1 - mat.cropU0) > 1e-9f ? (mat.cropU1 - mat.cropU0) : 1.0f;
			const float spanV = (mat.cropV1 - mat.cropV0) > 1e-9f ? (mat.cropV1 - mat.cropV0) : 1.0f;

			const std::vector<AuExpKn5::Vertex>& v = model.parts[q].vertices;
			const std::vector<unsigned short>& idx = model.parts[q].indices;

			for (size_t t = 0; t + 2 < idx.size(); t += 3)
			{
				if (idx[t] >= v.size() || idx[t + 1] >= v.size() || idx[t + 2] >= v.size())
				{
					continue;
				}

				const AuExpKn5::Vertex* c[3] = { &v[idx[t]], &v[idx[t + 1]], &v[idx[t + 2]] };
				float u[3], w[3];

				for (int k = 0; k < 3; k++)
				{
					u[k] = second ? (c[k]->u1 - mat.cropU0) / spanU : c[k]->u;
					w[k] = second ? (c[k]->v1 - mat.cropV0) / spanV : c[k]->v;
				}

				const float ax = c[1]->px - c[0]->px, ay = c[1]->py - c[0]->py, az = c[1]->pz - c[0]->pz;
				const float bx = c[2]->px - c[0]->px, by = c[2]->py - c[0]->py, bz = c[2]->pz - c[0]->pz;
				const float cx = ay * bz - az * by, cy = az * bx - ax * bz, cz = ax * by - ay * bx;
				const double metres = 0.5 * sqrt((double)cx * cx + (double)cy * cy + (double)cz * cz);
				const double units = 0.5 * fabs((double)(u[1] - u[0]) * (w[2] - w[0])
					- (double)(u[2] - u[0]) * (w[1] - w[0]));

				if (metres > 1e-10)
				{
					area[m] += metres;
					weighted[m] += sqrt(units / metres) * metres;
				}
			}
		}

		for (size_t m = 0; m < model.materials.size(); m++)
		{
			model.materials[m].fibre = IsFibrePaint(model.materials[m]);

			//THE CABIN'S GRAIN TILES THE SAME WAY, at its own rate per metre - see
			//CABIN_GRAIN_REPEAT. Its note goes after the diffuse's own rather than over it.
			const int grainKind = CabinGrainOf(model.materials[m]);

			if (!model.materials[m].fibre && grainKind != 0 && area[m] > 0.0)
			{
				const double grainDensity = weighted[m] / area[m];

				if (grainDensity > 1e-4)
				{
					//No floor at 0.5, which the carbon paint's clamp has: on the 1000R, eleven
					//cabin materials span over 56 uv units a metre and sat on it, their grain
					//squeezed to hundreds of repeats a metre - mush. A tiny multiplier is fine.
					double repeat = CABIN_GRAIN_REPEAT[grainKind] / grainDensity;
					repeat = repeat < 0.001 ? 0.001 : (repeat > 5000.0 ? 5000.0 : repeat);
					detailRepeat[m] = (float)repeat;
				}

				char note[48];
				sprintf_s(note, "; %s x%.1f", CABIN_GRAIN_NAMES[grainKind] + 6, detailRepeat[m]);
				strncat_s(model.materials[m].diffuseNote, note, _TRUNCATE);
			}

			if (!model.materials[m].fibre || area[m] <= 0.0)
			{
				continue;
			}

			//uv units per metre. Nothing at all - every vertex on one uv, as the interior copy
			//of a stamped panel can be - leaves the paint's own tiling: it cannot show a weave
			//whatever it is set to, and a multiplier to infinity helps nothing.
			const double density = weighted[m] / area[m];

			if (density > 1e-4)
			{
				double repeat = 87.5 / density;
				repeat = repeat < 0.5 ? 0.5 : (repeat > 5000.0 ? 5000.0 : repeat);
				detailRepeat[m] = (float)repeat;
			}

			//TRUNCATED, NOT FATAL - sprintf_s ends the process on a line too long for its buffer,
			//and density is not clamped. See tools/test_buffers.py.
			_snprintf_s(model.materials[m].diffuseNote, _TRUNCATE,
				"carbon paint: twill in the detail map, x%.1f per uv unit (%.3f uv/m -> 87.5 repeats/m)",
				detailRepeat[m], density);
		}
	}

	//HOW TIGHT EACH PAINT'S HIGHLIGHT IS, from Automation's own gloss numbers.
	//
	//Open item: shine reads differently from Automation's own render. Every paint was given one
	//fleet-median exponent - 50, Kunos' - so a satin finish and a mirror finish came out
	//identical, whatever the builder set. Automation keeps two numbers per paint and the script
	//now carries both (see PaintShine): `Base Shininess`, which every paint has, and
	//`editable_Roughness`, which only the paints offering that slider do.
	//
	//ROUGHNESS IS USED ABSOLUTELY, SHININESS RELATIVELY, and that asymmetry is the point.
	//Roughness is a standard PBR quantity, and the standard conversion to a Blinn exponent,
	//2/r^2 - 2, lands Kunos' own materials where they actually sit: their paint exponent of 50
	//is r = 0.20, cabin plastic 40 is 0.22, fabric 15 is 0.34. Those are believable numbers for
	//those surfaces, which is the check that the conversion is on the right scale.
	//
	//`Base Shininess` has no such anchor - nothing here knows what scale Automation's slider is
	//on - so it is only ever compared with the OTHER paints on the same car. The car's median
	//paint keeps exactly the exponent it has today and the rest move around it, which means a
	//car with one paint cannot change at all and no car can drift away from the fleet value.
	//The report prints the raw numbers so the scale can be settled by looking at a real car.
	std::vector<float> paintExponent(model.materials.size(), 0.0f);

	{
		std::vector<float> shines;

		for (size_t m = 0; m < model.materials.size(); m++)
		{
			if (strcmp(ShadeClassOf(model.materials[m]), "paint") == 0
				&& model.materials[m].shine >= 0.0f)
			{
				shines.push_back(model.materials[m].shine);
			}
		}

		std::sort(shines.begin(), shines.end());

		const float median = shines.empty() ? -1.0f : shines[shines.size() / 2];

		for (size_t m = 0; m < model.materials.size(); m++)
		{
			const AuExpKn5::Material& mat = model.materials[m];

			if (strcmp(ShadeClassOf(mat), "paint") != 0)
			{
				continue;
			}

			float shade[7];
			ShadeValuesFor("paint", shade);

			//AUTOMATION'S OWN CLEAR COAT ROUGHNESS FIRST, where the material carries one: it is
			//this material's number rather than a paint's matched to it by tint.
			if (mat.clearCoat > 0.005f && mat.clearCoat < 0.95f)
			{
				float exponent = 2.0f / (mat.clearCoat * mat.clearCoat) - 2.0f;
				exponent = exponent < 10.0f ? 10.0f : (exponent > 300.0f ? 300.0f : exponent);
				paintExponent[m] = exponent;

				//Truncated rather than fatal, like every note here - see tools/test_buffers.py
				_snprintf_s(mat.glossNote, _TRUNCATE, "clear coat roughness %.3f -> exponent %.0f",
					mat.clearCoat, exponent);
			}
			//A METALLIC PAINT IS TWO LAYERS, AND THIS SHADER HAS ONE HIGHLIGHT.
			//
			//In Automation the roughness belongs to the metallic BASE - broad, it is what makes
			//the flake show across a whole panel - while the clear coat above it is sharp. The
			//cutting shader paint has to use (ksPerPixelMultiMap_AT; CSP's car-paint shader has a
			//real clear coat but cannot alpha-test, so the stamp cut-outs vanish under it - tried
			//2026-12-02) has one highlight, and it ignores sunSpecular, Kunos' second, sun-only
			//one (also tried). So the exponent is the geometric middle of the two layers: the
			//base's own, from its roughness, and the class's clear-coat 50.
			//
			//Tuned in game on the Z-Line's "Revolutionary Gray" (white, metallic 0.98, roughness
			//0.34, flake 0.98) against Automation, and on the same car's 0.75 metallic trims. The
			//strength, diffuse and reflection that go with it are in paintMetal below. The
			//earlier rule here - keep the tight car-paint highlight on any flake paint - was the
			//wrong way round: the flake only showed with the highlight broadened.
			else if (PaintMetalOf(mat) >= 0.05f && mat.rough > 0.02f && mat.rough < 0.95f)
			{
				float base = 2.0f / (mat.rough * mat.rough) - 2.0f;
				base = base < 10.0f ? 10.0f : (base > 300.0f ? 300.0f : base);
				paintExponent[m] = sqrtf(base * shade[3]);

				_snprintf_s(mat.glossNote, _TRUNCATE, "metallic %.2f, base roughness %.3f -> exponent %.0f",
					PaintMetalOf(mat), mat.rough, paintExponent[m]);
			}
			else if (mat.rough > 0.02f && mat.rough < 0.95f)
			{
				float exponent = 2.0f / (mat.rough * mat.rough) - 2.0f;
				exponent = exponent < 10.0f ? 10.0f : (exponent > 300.0f ? 300.0f : exponent);
				paintExponent[m] = exponent;

				_snprintf_s(mat.glossNote, _TRUNCATE, "roughness %.3f -> exponent %.0f", mat.rough, exponent);
			}
			else if (mat.shine >= 0.0f && median > 0.0f && shines.size() > 1)
			{
				//Squared, because a highlight's tightness goes as the square of the gloss:
				//twice as glossy is a quarter of the spread. Clamped so no single odd paint
				//can take a car outside the range real cars sit in.
				float ratio = mat.shine / median;
				ratio = ratio < 0.6f ? 0.6f : (ratio > 1.8f ? 1.8f : ratio);

				paintExponent[m] = shade[3] * ratio * ratio;

				_snprintf_s(mat.glossNote, _TRUNCATE, "shininess %.3f of %.3f median -> exponent %.0f",
					mat.shine, median, paintExponent[m]);
			}
		}
	}

	out.Int((int)model.materials.size());

	//How many materials have already gone out under each name
	std::map<std::string, unsigned int> nameCounts;

	for (size_t i = 0; i < model.materials.size(); i++)
	{
		const bool glass = model.materials[i].transparent;

		//A LENS IS A LAMP OR A COLOURED PANE. A windscreen is neither.
		//
		//This used to ask for SATURATION alone, which a white lens cannot have: reversing
		//lights and headlight covers fell through to the windscreen values - ksAmbient and
		//ksDiffuse at 0.1, built so a screen shows only its reflections - and rendered at a
		//tenth of their albedo. That is why foggy lights came out grey or near-black.
		//
		//Brightness would separate them on the cars measured so far, and is not used: the
		//neutral glass runs 242, 227, 200, 200, 200 and 162 for lamps against 140, 22 and 10
		//for windows, and twenty-two points is a coincidence rather than a rule. The lamp
		//names are the real signal and are already trusted elsewhere in this exporter.
		const int lr = model.materials[i].r, lg = model.materials[i].g, lb = model.materials[i].b;

		const int lmax = (lr > lg ? (lr > lb ? lr : lb) : (lg > lb ? lg : lb));
		const int lmin = (lr < lg ? (lr < lb ? lr : lb) : (lg < lb ? lg : lb));

		//Saturation stays as the fallback, for a coloured pane that is not one of the four
		const bool lens = glass
			&& (IsLampMaterial(model.materials[i].name) || (lmax - lmin) > 40);

		//Unique, always - AC keys its materials by NAME, not by index.
		//
		//Automation reuses one material name across many instances that differ in what
		//matters here: their stamp layer and their textures. Written out as-is, every
		//duplicate collapsed onto the FIRST material of that name and inherited its
		//texture and its cutout mask. It is why "some materials get cut and some do not",
		//why a body-coloured molding rendered in the body's own paint instead of its own
		//texture, and why only some of the lettering ever came good - six materials all
		//called TextMaterial_Black_Inst, sharing one glyph between them.
		//
		//Proved by renaming two materials in a finished kn5, changing nothing else.
		std::string uniqueName = model.materials[i].name;

		if (nameCounts[uniqueName]++ > 0)
		{
			char suffix[24];
			sprintf_s(suffix, "_%u", (unsigned int)i);
			uniqueName += suffix;
		}

		out.String(uniqueName.c_str());

		//These are copied from the glass materials of stock cars rather than invented.
		//Both the Miata and the AE86 use ksPerPixelReflection for their side glass, with
		//alphaBlendMode 1, alphaTested 0, and TEN properties - the extra five being
		//ksAlphaRef and the four fresnel controls.
		//
		//That property list is the part that matters. A first version asked for
		//ksPerPixelAlpha but still sent the five generic properties an opaque panel uses,
		//so the shader got no ksAlphaRef at all and discarded every pixel - the glass was
		//invisible at any texture alpha, which looked like a transparency problem and was
		//actually a missing-property problem.
		//Three cases now. Glass blends, a cutout material alpha-TESTS - discarding the
		//pixel outright rather than blending it, which is what makes a hole read as a hole
		//with a hard edge - and everything else is plain lit geometry.
		//
		//ksPerPixelAT is the stock alpha-test shader, taken from cars that use it: the Fit,
		//the Morgan and the X-Bow all pair it with alphaBlendMode 0 and alphaTested 1.
		//A brake rotor is solid metal. Automation flags nearly everything alpha tested, and
		//left on, that would put ksAlphaRef into a shader whose property list has no room
		//for it - so the disc is taken out of the cutout path entirely.
		const bool discShader = !glass && model.materials[i].brakeDisc;

		//AC's own tyre shader. Not just a nicer look: Content Manager's LOD generator finds
		//tyres by shader - its $Tyres rule asks for "shader:ksTyres" - so this is also the
		//rule this exporter has never matched.
		const bool tyreShader = !glass && !discShader && model.materials[i].tyre;

		//ALPHA TESTED ONLY WHERE THERE IS SOMETHING TO CUT.
		//
		//Automation flags nearly everything alpha tested - 98.4% of this car's triangles -
		//but 44 of its 96 tested materials come out of the mask pass with nothing to cut:
		//no hole in the diffuse alpha, no opacity map, no stamp layer. Testing those costs
		//AC the early depth pass over 110,000 triangles and rejects not one pixel.
		//
		//It also cost the whole car at LOD D. Content Manager's generator removes
		//"materialBlendMode:alphaTest" at that stage - a fair rule for a Kunos car, where
		//alpha testing means a grille or a decal - and on this one it deleted everything
		//except the generated floor pan, which is why LOD D was a single black slab.
		//
		//Only the three sources that leave a mask behind count. A stamp that was looked at
		//and turned down still writes why into maskSource ("stampNA", "stampVsMap",
		//"stampGlassAll") so the report can say so, and testing against "none" read those
		//as cutouts - the very materials the rejection had just emptied.
		const bool masksSomething = strcmp(model.materials[i].maskSource, "diffuse") == 0
			|| strcmp(model.materials[i].maskSource, "stamp") == 0
			|| strcmp(model.materials[i].maskSource, "opacity") == 0;

		//A LAMP IS ITS SYMBOL AND NOTHING ELSE, so it is alpha tested whatever Automation
		//said: the sheet drawn above carries the icon in its alpha and nothing anywhere else,
		//and testing against it is what leaves a symbol on the panel instead of a black box.
		//Automation flags these alpha tested itself, with a cutoff of one part in 255 - the
		//mod means the same thing by it, and only ever shipped a blank sheet to test against.
		const bool lamp = IsTellTaleMaterial(model.materials[i].name) && !tellTaleDds.empty();

		const bool cutout = !glass && !discShader
			&& (lamp || (model.materials[i].alphaTest && masksSomething));

		//What this surface is, and how it should shade. One classifier, one table of values,
		//both measured off the stock cars rather than chosen.
		const char* shadeClass = ShadeClassOf(model.materials[i]);

		float shade[7];
		ShadeValuesFor(shadeClass, shade);

		strncpy_s(model.materials[i].shadeClass, shadeClass, _TRUNCATE);

		//AUTOMATION'S OWN ROUGHNESS OVER THE CLASS'S GUESS - see SurfaceExponent. Only for the
		//classes that were a guess from the name; paint, carbon, chrome, glass, tyres, discs and
		//the warning lamps each have their own measured handling and keep it. Ambient, diffuse and
		//the fresnel stay the class's: those are what hold each colour where Automation shows it.
		{
			const AuExpKn5::Material& m = model.materials[i];
			const bool fromName = strcmp(shadeClass, "plastic") == 0
				|| strcmp(shadeClass, "fabric") == 0 || strcmp(shadeClass, "leather") == 0
				|| strcmp(shadeClass, "matte") == 0 || strcmp(shadeClass, "default") == 0
				|| strcmp(shadeClass, "metal") == 0 || strcmp(shadeClass, "brightmetal") == 0;

			//A MAPPED ROUGHNESS OR METALNESS IS THE MAP'S AVERAGE TIMES ITS SCALAR - which is how
			//BeamNG and Unreal combine them - so a material carrying one is no longer left to its
			//class. Alcantara's x2 means something only once its map is read; carpet's x1 over a
			//map said nothing at all on its own.
			float rough = m.autoRough;
			float metal = m.autoMetal;
			bool roughFromMap = false;
			float mean = 0.0f;

			if (fromName && m.roughTexture != nullptr && MapMean(m.roughTexture, m.roughChannel, mean))
			{
				rough = mean * m.autoRough;
				rough = rough < 0.0f ? 0.0f : (rough > 1.0f ? 1.0f : rough);
				roughFromMap = true;
			}

			if (fromName && m.metalTexture != nullptr && MapMean(m.metalTexture, m.metalChannel, mean))
			{
				metal = mean * m.autoMetal;
				metal = metal < 0.0f ? 0.0f : (metal > 1.0f ? 1.0f : metal);
			}

			if (fromName && !glass && !m.tyre && !m.brakeDisc && !IsTellTaleMaterial(m.name)
				&& AuthoredRoughness(rough, metal, m.autoSpec, m.roughTextured && !roughFromMap))
			{
				const float before[2] = { shade[2], shade[3] };
				const bool metallic = AuExpKn5::IsMetalClass(shadeClass) || metal >= 0.5f;

				shade[3] = SurfaceExponent(rough);

				if (!metallic)
				{
					shade[2] = DielectricSpecular(rough);
				}

				char note[64];
				_snprintf_s(note, _TRUNCATE, "%sAutomation r%.2f%s m%.2f: spec %.2f->%.2f exp %.0f->%.0f",
					m.glossNote[0] != 0 ? "; " : "", rough, roughFromMap ? "(map)" : "", metal,
					before[0], shade[2], before[1], shade[3]);
				strncat_s(m.glossNote, note, _TRUNCATE);
			}
		}

		//A WARNING LAMP IS ONLY ITS OWN GLOW.
		//
		//Its diffuse is white now, so left to shade normally it would sit on the dash as a
		//white blob lit by the cabin - eleven of them, permanently on. Zeroing the three
		//terms that answer to outside light leaves the emissive term alone: black when the
		//script has not lit it, the lamp's own colour when it has. The exponent is left
		//where it is; with no specular to shape, it shapes nothing.
		const bool tellTale = IsTellTaleMaterial(model.materials[i].name);

		const float solidValues[5] = { tellTale ? 0.0f : shade[0], tellTale ? 0.0f : shade[1],
			tellTale ? 0.0f : shade[2], shade[3], 0.0f };

		//A normal map only reaches the shader if the material also has a diffuse map to
		//shade, and only on the non-glass shaders - glass keeps ksPerPixelReflection,
		//whose fresnel is what makes a window read as one.
		//Cutout materials only. ksPerPixelAT_NM takes the same six properties as
		//ksPerPixelAT, which is verified against Kunos content; the plain ksPerPixelNM
		//carries TWELVE there - fresnel terms, nmObjectSpace, isAdditive - and writing five
		//would be a guess. 99 of 111 materials are alpha tested, so this gives up almost
		//nothing to stay on the layout that is known to be right.
		//No longer cutout-only. ksPerPixelNM is now measured rather than guessed at: 665
		//opaque materials across the Kunos cars carry it with twelve properties in a fixed
		//order and two slots, so a material that does not need to be alpha tested can keep
		//its normal map instead of falling back to plain ksPerPixel and losing the relief.
		//
		//Glass, brake discs and paint pick their own shaders and their own slot lists, and
		//each of those is tested BEFORE this one wherever it is used.
		const bool withNormal = !glass && !discShader
			&& textureOwner[i] >= 0 && normalOwner[i] >= 0;

		//ksPerPixelAT_NM is the stock alpha-tested normal-mapped shader, and it takes the
		//SAME six properties as ksPerPixelAT - the abarth's INT_NetSide carries exactly
		//this set with two slots, txDiffuse and txNormal. So the only change a normal map
		//makes is the shader name and the extra slot.
		//Car paint goes on ksPerPixelMultiMap_AT, which is where AC's gloss comes from.
		//
		//ksPerPixelAT carries six properties and no fresnel at all, so paint came out flat -
		//no glancing-angle reflection, which is most of what makes paint read as paint. The
		//MultiMap family adds fresnelC, fresnelEXP and fresnelMaxLevel, and Kunos put their
		//body paint on it: CAR_Carpaint is ksPerPixelMultiMap_damage_dirt with specular 1.0
		//and fresnel 0.05/3.5/0.6.
		//
		//The _AT variant is the one that matters here, because our body still has to alpha
		//test for the stamp cutouts. It exists and Kunos use it with alphaTested=1 on twelve
		//materials, so gloss and cutouts are not a trade-off after all. It takes SIXTEEN
		//properties - not the eighteen the damage_dirt variant has - and four slots.
		//Anything shiny goes on the MultiMap shader, not just paint.
		//
		//Metal on ksPerPixelAT has no fresnel, so it renders as flat grey paint however high
		//its specular is set - there is simply no glancing-angle term in that shader. Carbon
		//has the same problem. Kunos put both on MultiMap and it is what makes them read as
		//metal and carbon rather than as coloured plastic.
		const bool paintShader = !glass && UsesMultiMap(model.materials[i]);

		//CARBON GOES ON THE DETAIL-NORMAL SHADER, because a weave has to TILE.
		//
		//ksPerPixelMultiMap_AT has no detail normal slot, so the weave could only go in
		//txNormal, where it is stretched ONCE across a whole panel - tows three millimetres
		//wide came out a hand's breadth across. ksPerPixelMultiMap_NMDetail is stock AC (it
		//has its own page under system/shaders/html) and carries txNormalDetail with its own
		//UV multiplier. A GT3 that does carbon properly tiles it 1000 times and leaves the
		//base normal flat.
		//Carbon no longer comes down here: its weave is drawn into the colour instead, where
		//it shows from any angle rather than needing the light to fall right. Kept for the
		//next material that genuinely wants a tiled normal.
		const bool weaveShader = paintShader && weaveOwner[i] >= 0
			&& strcmp(ShadeClassOf(model.materials[i]), "carbon") != 0;

		//CHROME IS A MIRROR, AND MIRRORS NEED THE REFLECTION SHADER.
		//
		//Chrome was going out on ksPerPixelMultiMap_AT with the rest of the shiny classes.
		//Checked against the stock cars: EVERY chrome material Kunos ship - INT_Cromato,
		//Chrome, MAT_Cromato, MAT_Dettagli_Cromato - is on ksPerPixelReflection, which is
		//the shader that actually samples the environment. MultiMap only has a specular
		//highlight, so a chrome rim came out as a grey disc with a hot spot on it.
		//
		//NOT when it is a cutout. ksPerPixelReflection carries ONE texture slot, so there
		//is nowhere to put the mask that the MultiMap path hides in txNormal's alpha, and a
		//chrome trim piece with a stamp cut through it would come back solid. Those stay
		//where they were: a mirror finish is worth less than the right shape.
		const bool chromeShader = !glass && !discShader && !cutout
			&& strcmp(shadeClass, "chrome") == 0;

		//ksBrakeDisc is AC's own rotor shader and the whole reason the discs glow.
		//
		//It is not just a look: AC drives its glowLevel off the brake temperature the
		//physics is already computing, and CSP's [BRAKEDISC_FX] finds discs by asking for
		//"shader:ksBrakeDisc?" - by shader, not by name - so putting the material on it
		//buys the stock heat glow and CSP's wear and anisotropic lighting at the same time.
		//48 of 55 stock cars use it.
		out.String(discShader ? "ksBrakeDisc"
			: (tyreShader ? "ksTyres"
			: ((glass || chromeShader) ? "ksPerPixelReflection"
			: (weaveShader ? "ksPerPixelMultiMap_NMDetail"
			: (paintShader ? "ksPerPixelMultiMap_AT"
			: (cutout ? (withNormal ? "ksPerPixelAT_NM" : "ksPerPixelAT")
			: (withNormal ? "ksPerPixelNM" : "ksPerPixel")))))));

		//alphaBlendMode then alphaTested, one byte each. Blending and testing are separate
		//things: glass blends and does not test, a cutout tests and does not blend.
		out.Byte(glass ? 1 : 0);
		out.Byte(cutout ? 1 : 0);
		out.Int(0);

		//Exactly the AE86's EXT_glass values for the glass, and the plain lit set otherwise
		const char* glassNames[10] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP",
			"ksEmissive", "ksAlphaRef", "fresnelC", "fresnelEXP", "isAdditive", "fresnelMaxLevel" };
		//Windscreen values from the stock cars; a lens gets enough ambient and diffuse to
		//show the colour it is tinted, with the reflection kept for the wet-plastic look
		const float clearGlassValues[10] = { 0.1f, 0.1f, 3.0f, 850.0f, 0.0f, 0.0f, 0.1f, 2.5f, 0.0f, 0.6f };
		const float lensValues[10]       = { 0.4f, 0.6f, 1.5f, 200.0f, 0.0f, 0.0f, 0.2f, 2.0f, 0.0f, 0.35f };

		const float* glassValues = lens ? lensValues : clearGlassValues;

		//Shading picked from what the material IS, with the numbers taken off stock cars.
		//
		//One fixed set for everything was ksSpecular 0.2 and ksSpecularEXP 20, which is a
		//weak highlight spread very broadly - the car came out matte, "almost like clay".
		//Averaged over 1452 Kunos materials the same figures are 0.62/80 for paint, 0.71/80
		//for metal and 0.59/74 for carbon, so the old values were about a third of the
		//strength at a quarter of the tightness.
		//
		//Classifying by material NAME is safe in a way it is not for fixtures: these names
		//come from Automation's own material library, not from what a user called something,
		//so MI_CarbonFiber really is carbon whatever shape it was used on. It is the same
		//reason the light materials can be trusted.
		const char* solidNames[5] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP", "ksEmissive" };

		//ksPerPixelNM's twelve, in the order every Kunos car writes them.
		//
		//The tail six are all left at the values that change nothing: fresnel is off, which
		//is what these materials already looked like on ksPerPixelAT_NM - that shader has no
		//fresnel term at all - so this swap keeps the appearance and only stops the alpha
		//test. Kunos' own median is fresnelMaxLevel 0.05, but adopting it would quietly
		//restyle 110,000 triangles' worth of surface in a change that is not about looks.
		const char* nmNames[12] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP",
			"ksEmissive", "ksAlphaRef", "fresnelC", "fresnelEXP", "nmObjectSpace",
			"isAdditive", "fresnelMaxLevel", "boh" };

		const float nmValues[12] = { solidValues[0], solidValues[1], solidValues[2],
			solidValues[3], 0.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 0.0f, 0.0f };

		//A cutout carries the same five plus ksAlphaRef, which is the threshold the shader
		//discards below.
		const char* cutoutNames[6] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP",
			"ksEmissive", "ksAlphaRef" };

		//Zero, exactly as every stock car does it.
		//
		//This was tried both ways in the game, without re-exporting, by rewriting the
		//float in a finished kn5. Automation's own cutoff of 0.3333 left the car solid;
		//84, on a theory that BeamNG's alphaRef 84 meant a 0..255 scale, cost the car its
		//shadow entirely - which is what proves the shadow pass reads this as 0..1 and
		//that 84 discards every texel. Zero is what all 311 alpha tested materials across
		//sixty Kunos cars carry, and the masks written here are strictly 0 or 255, so
		//wherever the shader's own default threshold sits, it separates them.
		const float cutoffRef = 0.0f;

		const float cutoutValues[6] = { solidValues[0], solidValues[1], solidValues[2],
			solidValues[3], 0.0f, cutoffRef };

		//Taken off Kunos's own paint.
		//
		//useDetail USED TO BE OFF here, on the grounds that there was no detail map worth
		//pointing at. That turned out to be the whole reason Content Manager's Flakes slider
		//appeared to do nothing: it writes its flake pattern into the paint diffuse's ALPHA,
		//and useDetail=0 is the switch that stops the shader reading it. The map itself is a
		//flat constant even on Kunos's cars, so "no detail map worth pointing at" was true
		//and beside the point.
		//
		//Only paint gets it. Metal, chrome and carbon share this shader and this property
		//block, and none of them has a flake channel for it to read.
		const char* paintNames[16] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP",
			"ksEmissive", "ksAlphaRef", "fresnelC", "fresnelEXP", "fresnelMaxLevel",
			"nmObjectSpace", "isAdditive", "useDetail", "detailUVMultiplier",
			"shadowBiasMult", "normalUVMultiplier", "boh" };

		const bool paintDetail = strcmp(shadeClass, "paint") == 0;

		//The cabin reads its grain through the detail slot as well, but NOT additively: Kunos'
		//cabin materials write isAdditive 0 by a wide margin, and 2 is paint's own switch.
		const bool cabinDetail = CabinGrainOf(model.materials[i]) != 0
			&& model.materials[i].detailTexture[0] != 0;

		//THIS ONCE SAID "every metal material in the stock cars sets isAdditive", on the
		//evidence of the 458's rim, its interior aluminium and the M3's rim. Across all 121
		//ks_* cars the majority do the opposite - 59 of 80 metal materials write zero, and
		//that holds within each class (rims 25 zero to 12 one, plain metal 34 to 4).
		//
		//Additive blending adds the shading to whatever is behind rather than replacing it,
		//so on a dark surface it is barely visible and on a bright one it blows out. Kunos
		//reach for it on a minority of rims, seemingly by choice; the default is off, and off
		//is what an exporter with no way to tell the two cases apart should write.
		//
		//PAINT IS THE EXCEPTION, AND IT IS TWO. This was flat zero for everything, and that is
		//the switch that decides whether the shader reads the detail map's alpha at all: with it
		//at zero the flake pattern was written, pointed at, and never looked at, which is the
		//"flakes don't seem to work" reported once they were added.
		//
		//Measured across the 114 stock cars: of the MultiMap paint materials that switch useDetail
		//on, 116 write 2 against 31 writing zero - and among the ones pointing txDetail at
		//metal_detail.dds, which IS the flake texture, it is 99 against 11. Kunos' mx5 writes 2.
		const float paintAdditive = paintDetail ? 2.0f : 0.0f;

		//The paint's own exponent where Automation gave us one - see paintExponent
		const float glossEXP = paintDetail && paintExponent[i] > 0.0f ? paintExponent[i] : shade[3];

		//A METALLIC PAINT'S LIGHT COMES FROM ITS HIGHLIGHT AND REFLECTION, NOT ITS DIFFUSE.
		//
		//A real metal has almost no diffuse, so lighting it like a plain paint made the
		//Z-Line's white 0.98 metallic too bright in sun and too dark in a showroom - the two
		//places light it through different terms. Diffuse comes down and the highlight goes
		//up with metallic. Reflection comes down too: this shader cannot blur it, so at full
		//strength a rough metal mirrored the sky as a blue cast across the whole body.
		//Tuned in game 2026-12-02 (see paintExponent); a paint below 0.05 metallic is untouched.
		const float metal = paintDetail ? PaintMetalOf(model.materials[i]) : 0.0f;
		const float metalScale = metal >= 0.05f ? 1.0f - 0.4f * metal : 1.0f;
		const float metalSpec = metal >= 0.05f ? 1.0f + metal : 1.0f;

		const float paintValues[16] = { shade[0], shade[1] * metalScale, shade[2] * metalSpec, glossEXP,
			0.0f, 0.0f, shade[4] * metalScale, shade[5], shade[6] * metalScale, 0.0f,
			paintAdditive,
			(paintDetail || cabinDetail) ? 1.0f : 0.0f,
			//35 is what the 458 tiles its detail at; 20 was a guess made while the whole
			//path was switched off and therefore never seen. A carbon paint tiles its weave at
			//its own measured rate - see detailRepeat - and the cabin its grain.
			(paintDetail || cabinDetail) ? detailRepeat[i] : 20.0f,
			0.0f, 0.0f, 0.0f };

		//Twelve, in this order, measured off the abarth 595's RT_Brake_DISC. blurLevel and
		//glowLevel are both zero on disk - AC writes them at runtime from wheel speed and
		//brake temperature, and they are the two that make the disc blur and glow.
		const char* discNames[12] = { "ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP",
			"ksEmissive", "ksAlphaRef", "blurLevel", "glowLevel", "fresnelC", "fresnelEXP",
			"isAdditive", "fresnelMaxLevel" };

		//MEASURED, after the user reported the discs reading too bright. Every ksBrakeDisc
		//material in the installed fleet - 1504 of them across 1424 cars:
		//
		//    ksAmbient      p25 0.20   MEDIAN 0.30   p75 0.30      ours 0.30, already right
		//    ksDiffuse      p25 0.20   MEDIAN 0.30   p75 0.40      ours was 0.70
		//    ksSpecular     p25 0.10   MEDIAN 0.20   p75 0.50      ours was 1.00
		//    ksSpecularEXP  p25 20     MEDIAN 50     p75 100       ours 100, inside the range
		//
		//Diffuse at more than double the median and specular at five times it is the whole of
		//"a bit bright", and both are now the fleet median. The exponent is left alone: it
		//decides how TIGHT the highlight is rather than how bright, and 100 is a value real
		//cars use.
		const float discValues[12] = { 0.3f, 0.3f, 0.2f, 100.0f, 0.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 2.0f, 0.0f, 0.1f };

		//ksTyres' twelve, in the order the stock cars write them. Read straight off
		//abarth500's CAR_GommaBattistrada rather than invented - and the one that matters is
		//ksSpecularEXP at 5, against the 30 the tyre used to get, which is the difference
		//between embossed lettering that catches light and lettering that disappears.
		static const char* tyreNames[12] =
		{
			"ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP", "ksEmissive",
			"ksAlphaRef", "blurLevel", "dirtyLevel", "fresnelC", "fresnelEXP",
			"isAdditive", "fresnelMaxLevel"
		};

		const float tyreValues[12] = { 0.2f, 0.4f, 0.1f, 5.0f, 0.0f, 0.0f, 0.0f, 0.0f,
			0.0f, 2.0f, 0.0f, 0.025f };

		//Chrome borrows the reflection shader's property SET - the same ten names, in the
		//same order - but its own numbers off the shade table. isAdditive stays 0: chrome is
		//opaque, and only glass adds.
		const float chromeValues[10] = { shade[0], shade[1], shade[2], shade[3], 0.0f, 0.0f,
			shade[4], shade[5], 0.0f, shade[6] };

		//ksPerPixelMultiMap_NMDetail's fourteen, in the order AC's own shader page lists
		//them - not guessed. The numbers are read off a GT3's INT_Carbon, which is what
		//correct carbon in this game is set to:
		//
		//  ambient 0.4  diffuse 0.4  specular 0.3  EXP 30
		//  fresnel 0.02 / 3.5 / 0.02   useDetail 1   detailUV 1000   blend 0.5
		//
		//The exponent matters as much as the weave: 70 is a pinpoint and relief a fraction
		//of a millimetre deep reflects nothing into it, which is the same reason embossed
		//tyre lettering was invisible until it moved to an exponent of 5.
		static const char* weaveNames[14] =
		{
			"ksAmbient", "ksDiffuse", "ksSpecular", "ksSpecularEXP", "ksEmissive",
			"ksAlphaRef", "fresnelC", "fresnelEXP", "fresnelMaxLevel", "isAdditive",
			"useDetail", "detailUVMultiplier", "shadowBiasMult", "detailNormalBlend"
		};

		//useDetail is on, which is safe because ac_detail_flat.dds is pure white and the
		//detail colour is a multiplier - see the note beside that placeholder.
		const float weaveValues[14] = { 0.4f, 0.4f, 0.3f, 30.0f, 0.0f, 0.0f,
			//ksAlphaRef stays 0, as it does on every other path here - AC ignores DXT1
			//punch-through and a non-zero ref is what stopped cutouts working before
			0.02f, 3.5f, 0.02f, 0.0f, 1.0f, 1000.0f, 0.0f, 0.5f };

		const int propertyCount = weaveShader ? 14
			: (discShader ? 12 : (tyreShader ? 12
			: ((glass || chromeShader) ? 10 : (paintShader ? 16
			: (cutout ? 6 : (withNormal ? 12 : 5))))));
		const char* const* names = weaveShader ? weaveNames
			: (discShader ? discNames : (tyreShader ? tyreNames
			: ((glass || chromeShader) ? glassNames : (paintShader ? paintNames
			: (cutout ? cutoutNames : (withNormal ? nmNames : solidNames))))));
		const float* values = weaveShader ? weaveValues
			: (discShader ? discValues : (tyreShader ? tyreValues
			: (chromeShader ? chromeValues
			: (glass ? glassValues : (paintShader ? paintValues
			: (cutout ? cutoutValues : (withNormal ? nmValues : solidValues)))))));

		out.Int(propertyCount);

		//KSEMISSIVE IS NOT THE FIRST FLOAT. A kn5 property is one float, then a vec2, then a
		//vec3, then a vec4, and AC reads each property from the slot of its own type - so a
		//colour written into the leading float is read as black. Measured on the stock cars:
		//abarth500's INT_Display and giulia's INT_display both leave that float at zero and
		//carry (3,3,3) and (2,2,2) in the VEC3, and the abarth's INT_DECALS_Emissive carries
		//(40,0,0) there for a red one.
		//
		//The warning lamps are the only thing here that glows on its own, and what they carry
		//is the UNLIT value: enough to make the icon a dark shape on the panel rather than
		//nothing at all, which is what an unlit telltale looks like. The script lifts the one
		//that is lit to 2.2 - about what Kunos light an instrument panel at - and puts it back
		//here when it goes out, so a car whose script never runs still shows its icons.
		float emissive3[3] = { 0.0f, 0.0f, 0.0f };

		if (tellTale)
		{
			emissive3[0] = emissive3[1] = emissive3[2] = 0.06f;
		}
		else if ((model.materials[i].emissiveTint & 0xFFFFFFu) != 0u && !glass
			&& model.materials[i].emissiveMultiplier > 0.0f)
		{
			//A MATERIAL THAT GLOWS BECAUSE AUTOMATION SAYS SO.
			//
			//Reported 2026-09-22: modded materials with special properties - some of them glow -
			//come through to BeamNG and not to us. The export SDK is the same one for both
			//exporters (the BeamNG dll installed beside ours reports interface version 29, and so
			//does this one), so nothing was missing from Automation's side: the glow arrives as
			//`GetEmmissiveTint()`, the exporter has been reading it into the material since the
			//report was written, and then nothing was ever done with it.
			//
			//Of 2618 materials across the 27 exported cars exactly ONE carries a non-zero
			//emissive tint - a modded material called `WhiteLED`, at FFFFFF - which is why this
			//was invisible until somebody built with modded parts.
			//
			//KSEMISSIVE MULTIPLIES THE DIFFUSE on every AC shader that has it, so what this can
			//express is "this material's own colour, lit". A tint that differs from the material's
			//base colour - a dark lens with a red glow - cannot be said exactly; the glow takes
			//the emissive tint's hue and the diffuse tints it, which is the closest a single
			//material gets.
			//
			//2.5 IS KUNOS' OWN LEVEL for a material that glows. Over the 121 ks_ cars, 149
			//materials carry a non-zero ksEmissive and the median peak channel is 2.1, with the
			//quartiles at 2.0 and 3.3 - the abarth's INT_Display is (3,3,3), the giulia's (2,2,2).
			//The forties and higher in that set are rev-limiter LEDs and decals meant to burn
			//out, which is not what an unknown modded material should be assumed to be.
			//
			//AUTOMATION'S OWN STRENGTH, since SDK interface 32: GetEmmissiveMultiplier, 1 unless a
			//material asks to glow harder or softer. It scales Kunos' level rather than replacing
			//it, so an ordinary glowing material still lands at 2.5. Zero means it does not glow.
			//Clamped at 8x (20 in AC), the top of what Kunos use for LEDs - the range Automation
			//hands out is not documented, and a stray large figure should not burn a car white.
			const unsigned int tint = model.materials[i].emissiveTint;
			const float level = 2.5f;
			const float strength = model.materials[i].emissiveMultiplier < 8.0f
				? model.materials[i].emissiveMultiplier : 8.0f;

			emissive3[0] = (float)((tint >> 16) & 0xFF) / 255.0f * level * strength;
			emissive3[1] = (float)((tint >> 8) & 0xFF) / 255.0f * level * strength;
			emissive3[2] = (float)(tint & 0xFF) / 255.0f * level * strength;

			char note[128];
			sprintf_s(note, "%sglows: emissive %06X at %.1f (Automation x%.2f)",
				model.materials[i].glossNote[0] != 0 ? "; " : "", tint & 0xFFFFFFu,
				level * strength, model.materials[i].emissiveMultiplier);
			strncat_s(model.materials[i].glossNote, note, _TRUNCATE);
		}

		const bool anyEmissive = emissive3[0] > 0.0f || emissive3[1] > 0.0f || emissive3[2] > 0.0f;

		for (int p = 0; p < propertyCount; p++)
		{
			const bool colourSlot = anyEmissive && strcmp(names[p], "ksEmissive") == 0;

			out.String(names[p]);
			out.Float(colourSlot ? 0.0f : values[p]);

			for (int pad = 0; pad < 9; pad++)
			{
				//pad 0 and 1 are the vec2, 2 to 4 the vec3, 5 to 8 the vec4
				out.Float(colourSlot && pad >= 2 && pad <= 4 ? emissive3[pad - 2] : 0.0f);
			}
		}

		char textureName[64];
		sprintf_s(textureName, "mat_%u.dds", (unsigned int)(textureOwner[i] >= 0 ? textureOwner[i] : 0));

		char normalName[64];
		sprintf_s(normalName, "nm_%u.dds", (unsigned int)(normalOwner[i] >= 0 ? normalOwner[i] : 0));

		if (tyreShader)
		{
			//Five, in the stock order. Only two of them are real: Automation gives a tyre
			//a diffuse and a normal map and nothing else, so the blurred pair point at the
			//same maps - the tyre does not smear at speed - and txDirty follows the diffuse,
			//which is inert while dirtyLevel is 0. The same compromise the disc makes.
			out.Int(5);

			out.String("txDiffuse");
			out.Int(0);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");

			out.String("txNormal");
			out.Int(1);
			out.String(normalOwner[i] >= 0 ? normalName : "ac_nm_flat.dds");

			out.String("txDirty");
			out.Int(2);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");

			out.String("txBlur");
			out.Int(3);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");

			out.String("txNormalBlur");
			out.Int(4);
			out.String(normalOwner[i] >= 0 ? normalName : "ac_nm_flat.dds");
		}
		else if (discShader)
		{
			//Five, in the order the stock discs carry them. txBlur and txNormalBlur are the
			//spinning versions AC crossfades to with speed; we have no separate blurred art,
			//so they point at the same maps, which simply means the disc does not smear.
			out.Int(5);

			out.String("txDiffuse");
			out.Int(0);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");

			out.String("txNormal");
			out.Int(1);
			out.String(normalOwner[i] >= 0 ? normalName : "ac_nm_flat.dds");

			//The heat ramp. AC multiplies this by glowLevel, so the disc goes from cold to
			//red hot without anything else being written.
			out.String("txGlow");
			out.Int(2);
			out.String("ac_brake_glow.dds");

			out.String("txBlur");
			out.Int(3);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");

			out.String("txNormalBlur");
			out.Int(4);
			out.String(normalOwner[i] >= 0 ? normalName : "ac_nm_flat.dds");
		}
		else if (chromeShader)
		{
			//ONE slot. ksPerPixelReflection takes txDiffuse and nothing else - the same
			//shape the glass path writes - so the normal map and the maps texture are gone,
			//which is why a masked material cannot come down this branch.
			out.Int(1);

			out.String("txDiffuse");
			out.Int(0);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");
		}
		else if (paintShader)
		{
			//All four, in slot order. Kunos never ship a MultiMap material with fewer.
			//Carbon adds a fifth, txNormalDetail, for the weave.
			out.Int(weaveShader ? 5 : 4);

			out.String("txDiffuse");
			out.Int(0);
			out.String(textureOwner[i] >= 0 ? textureName : "ac_detail_flat.dds");

			//THIS is the slot AC alpha tests against on the MultiMap shaders, so the
			//cutout-carrying map wins over both Automation's own normal map and the flat
			//stand-in. Without it the paint cannot be cut at all.
			char paintNormalName[64];
			sprintf_s(paintNormalName, "pnm_%u.dds", (unsigned int)i);

			//Automation's own normal map first, when there is no cutout competing for the
			//slot. A wheel with real surface relief is most of what separates a rendered
			//rim from a grey disc, and the tyre's tread lives here and nowhere else.
			//
			//Where a cutout DOES need this slot the mask wins, because without it the
			//material cannot be cut at all - see the note where paintNormals is built. Those
			//are flat panels, so the relief is the cheaper thing to give up.
			out.String("txNormal");
			out.Int(1);
			out.String(!paintNormals[i].empty() ? paintNormalName
				: (normalOwner[i] >= 0 ? normalName : "ac_nm_flat.dds"));

			//The class decides the gloss response. One shared map made a rim shade like
			//a painted panel, which is most of why the wheels came out looking flat.
			const char* shadeClass = ShadeClassOf(model.materials[i]);

			const bool metallic = AuExpKn5::IsMetalClass(shadeClass);

			//Paint gets the copy that belongs to its colour; everything else keeps the
			//shared one, because nothing offers a slider for those
			char paintMaps[64] = "";

			const bool ownMaps = ShopClassOf(model.materials[i]) != 0 && textureOwner[i] >= 0;

			if (ownMaps)
			{
				sprintf_s(paintMaps, "pmaps_%d.dds", textureOwner[i]);
			}

			out.String("txMaps");
			out.Int(2);
			out.String(ownMaps ? paintMaps
				: (metallic ? "ac_maps_metal.dds"
				: (strcmp(shadeClass, "carbon") == 0 ? "ac_maps_carbon.dds"
				: (CabinGrainOf(model.materials[i]) != 0 ? "ac_maps_cabin.dds"
					: "ac_maps_paint.dds"))));

			out.String("txDetail");
			out.Int(3);
			out.String(model.materials[i].detailTexture[0] != 0
				? model.materials[i].detailTexture : "ac_detail_flat.dds");

			//THE FIFTH SLOT, AND THE WHOLE POINT OF THIS SHADER.
			//
			//The weave, tiled by detailUVMultiplier rather than stretched once across the
			//panel. Only ksPerPixelMultiMap_NMDetail has this slot, which is why carbon had
			//to leave ksPerPixelMultiMap_AT to get it.
			if (weaveShader)
			{
				char weaveName[64];
				sprintf_s(weaveName, "wv_%u.dds", (unsigned int)weaveOwner[i]);

				out.String("txNormalDetail");
				out.Int(4);
				out.String(weaveName);
			}
		}
		else if (lamp || textureOwner[i] >= 0)
		{
			out.Int(withNormal && !lamp ? 2 : 1);
			out.String("txDiffuse");
			out.Int(0);
			out.String(lamp ? "telltales.dds" : textureName);

			if (withNormal && !lamp)
			{
				out.String("txNormal");
				out.Int(1);
				out.String(normalName);
			}
		}
		else
		{
			out.Int(0);
		}
	}

	//BODY carries the vertical correction that puts Automation's model space onto AC's,
	//where y = 0 is the ground. That the ground is y = 0 in AC is not a guess: across 103
	//stock cars GRAPHICS_OFFSET.Y matches -(tyre radius - BASEY), the height of the CG
	//above the road, to a mean error of 4 cm.
	//
	//Finding the ground on Automation's side is the part that took three attempts. The
	//body's own bounds cannot tell you - its lowest vertex is whatever bodywork hangs
	//lowest, so reading it as "the ground" left the car sitting on its sills, and reading
	//it as "the bottom of the body" and lifting to the design ride height stood the car
	//too tall. The whole-car bounding box is no better, because fixtures like the rear
	//wing reach past the shell in both directions.
	//
	//A tyre settles it. Its lowest vertex is the contact patch, so that IS the ground.
	const float bodyOffsetY = geometry.groundKnown ? -geometry.groundY : 0.0f;

	//A two-sided material ships its chunks twice, so BODY's child count has to include the
	//copies. Getting this wrong does not fail loudly - every node after it is read at the
	//wrong offset instead.
	//
	//DECIDED ONCE, HERE, AND REUSED AT THE WRITE. This condition and the one at the write
	//site used to be written out twice, and the moment a third term was added to one of
	//them - the sealed-solid skip - they disagreed: BODY promised more children than it
	//wrote, and the reader walked off the end of the file. The car still looked fine at a
	//glance, which is exactly the failure this comment was already warning about. Two
	//copies of a condition is the bug; one answer in a vector is the fix.
	//
	//It also halves the work: IsSealedSolid is the expensive part and now runs once per
	//part rather than once per part per loop.
	//THE STEERING WHEEL, IF THE CAR NAMED ONE.
	//
	//ExportManager renames the fixture a `~prop:...,steering,...~` marker points at, and this
	//is where that name is picked up again. It must NOT be written as one of BODY's children:
	//AC turns the node called STEER_HR, and a mesh sitting in BODY's space turns about BODY's
	//origin - which is the middle of the car. That is exactly the reported fault, the wheel
	//swinging around a point far away from itself.
	//
	//So it comes out of BODY entirely and is hung under the STEER_HR dummy, with its vertices
	//moved to be relative to that dummy. Then the pivot is the wheel's own centre.
	//EVERY PART OF THE FIXTURE, not just the first one found.
	//
	//A fixture arrives as SEVERAL meshes - `..._87_0`, `..._87_1` and so on - and the manager
	//renames all of them. Taking only the first put one piece of the steering wheel under the
	//node and left the others named STEER_HR among BODY's children, where they neither turned
	//nor belonged. That is the reported "one part of the steering wheel is turning", and it left
	//two different meshes in the file answering to the same name.
	//
	//SAID ONCE AND MEANT TWICE. The loop below was widened to take every part, but the `break`
	//from the single-part version was left at the bottom of it, so it still stopped after the
	//first and the guard above it was dead code. The comment claimed one thing and the code did
	//another for two rounds of "the wheel still turns about the middle of the car" - read from
	//the output, where the leftover sat as a BODY child called STEER_HR in raw body coordinates,
	//204 vertices of it, against the 2910 that were correctly under the node.
	std::vector<int> steerParts;
	float steerCx = 0.0f, steerCy = 0.0f, steerCz = 0.0f;

	for (size_t i = 0; i < model.parts.size(); i++)
	{
		if (model.parts[i].name != "STEER_HR" || model.parts[i].vertices.empty())
		{
			continue;
		}

		steerParts.push_back((int)i);

		//The pivot comes from the first part; every sub-mesh of one fixture shares its origin.
		if (steerParts.size() > 1)
		{
			continue;
		}


		float lo[3] = { model.parts[i].vertices[0].px, model.parts[i].vertices[0].py,
			model.parts[i].vertices[0].pz };
		float hi[3] = { lo[0], lo[1], lo[2] };

		for (size_t v = 1; v < model.parts[i].vertices.size(); v++)
		{
			const AuExpKn5::Vertex& p = model.parts[i].vertices[v];
			const float xyz[3] = { p.px, p.py, p.pz };

			for (int k = 0; k < 3; k++)
			{
				if (xyz[k] < lo[k]) lo[k] = xyz[k];
				if (xyz[k] > hi[k]) hi[k] = xyz[k];
			}
		}

		//A PROP TURNS ABOUT THE FIXTURE'S OWN ORIGIN, not about the middle of its geometry.
		//
		//That is the point Automation places the fixture at and the point BeamNG rotates a prop
		//around - the marker's own Translation fields are an offset FROM it, which only means
		//anything if the origin is where the turning happens.
		//
		//The bounding-box centre was the first attempt and is right only for a mesh that is
		//symmetric about its mount. A steering wheel is not: the rim sits forward of the boss,
		//and anything modelled with a column or a spoke stalk pulls the box centre well off
		//the axis. Reported as the right fixture turning about the wrong point.
		//
		//The origin is carried on the part from capture, because the vertices are baked into
		//body space and the mount cannot be recovered from them afterwards.
		if (model.parts[i].originKnown)
		{
			steerCx = model.parts[i].originX;
			steerCy = model.parts[i].originY;
			steerCz = model.parts[i].originZ;
		}
		else
		{
			//Only for a part that arrived without a transform - better than nothing, and it
			//is what this did before.
			steerCx = (lo[0] + hi[0]) * 0.5f;
			steerCy = (lo[1] + hi[1]) * 0.5f;
			steerCz = (lo[2] + hi[2]) * 0.5f;
		}
	}

	//THE OTHER NAMED PROPS - needles and spinners. Same treatment as the steering wheel: AC
	//turns a NAMED OBJECT, so each needs its own node at its own pivot or it turns the car.
	//
	//The names come from the shared table, so this and the manager that applied them cannot
	//disagree about what to look for.
	//Every part of each named fixture, for the same reason as the steering wheel above.
	std::vector<int> propParts[AuExpKn5::PropSlotCount];
	float propPivot[AuExpKn5::PropSlotCount][3];
	int propCount = 0;

	for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
	{
		propPivot[p][0] = propPivot[p][1] = propPivot[p][2] = 0.0f;

		for (size_t i = 0; i < model.parts.size(); i++)
		{
			if (model.parts[i].name != AuExpKn5::PropSlots[p].object
				|| model.parts[i].vertices.empty())
			{
				continue;
			}

			propParts[p].push_back((int)i);

			if (propParts[p].size() > 1)
			{
				continue;
			}

			propCount++;

			//The fixture's own origin, for the same reason the steering wheel uses it: a
			//needle pivots at its spindle, which is nowhere near the middle of its geometry.
			if (model.parts[i].originKnown)
			{
				propPivot[p][0] = model.parts[i].originX;
				propPivot[p][1] = model.parts[i].originY;
				propPivot[p][2] = model.parts[i].originZ;
			}
			else
			{
				float lo[3] = { model.parts[i].vertices[0].px, model.parts[i].vertices[0].py,
					model.parts[i].vertices[0].pz };
				float hi[3] = { lo[0], lo[1], lo[2] };

				for (size_t v = 1; v < model.parts[i].vertices.size(); v++)
				{
					const AuExpKn5::Vertex& vert = model.parts[i].vertices[v];
					const float at[3] = { vert.px, vert.py, vert.pz };

					for (int k = 0; k < 3; k++)
					{
						if (at[k] < lo[k]) lo[k] = at[k];
						if (at[k] > hi[k]) hi[k] = at[k];
					}
				}

				for (int k = 0; k < 3; k++)
				{
					propPivot[p][k] = (lo[k] + hi[k]) * 0.5f;
				}
			}

		}
	}

	std::vector<char> wantsBack(model.parts.size(), 0);
	size_t backCopies = 0;

	for (size_t i = 0; i < model.parts.size(); i++)
	{
		const AuExpKn5::Material& m = model.materials[model.parts[i].material];

		if (m.twoSided && !m.transparent && !IsSealedSolid(model.parts[i]))
		{
			wantsBack[i] = 1;
			backCopies++;
		}
	}

	//COCKPIT_HR, holding the interior.
	//
	//AC hides it past [COCKPIT_HR] DISTANCE_SWITCH in lods.ini - which the exporter already
	//writes - so the interior stops being drawn from six metres out whether or not the car
	//has LODs at all.
	//
	//It matters more for LOD generation. Content Manager's generator finds interior meshes
	//with "parent:COCKPIT_HR" and drops the lot for LOD B and below; its own notes say to
	//set the node properly rather than list meshes by hand. Without it, 14% of this car's
	//triangles are seats and a dashboard that a reducer would carefully preserve for a view
	//nobody has from thirty metres away.
	//COUNTED FROM wantsBack, NOT FROM THE MATERIAL AGAIN. This loop was the THIRD copy of
	//"does this part get a back face", and it was the one missed when the sealed-solid skip
	//was added to the other two. It still asked the material directly, so it counted a back
	//copy for every two-sided interior part including the sealed ones that are no longer
	//written - COCKPIT_HR then declared more children than it had, and the reader nested
	//the two nodes that followed it, HUB_LF and HUB_RF, INSIDE THE COCKPIT. The front
	//wheels were drawn at the cockpit's position and both hubs vanished from the top level.
	//
	//It stayed hidden because it needs a car that has an interior AT ALL, and the Basedworks
	//was the first ever exported with one - the bug shipped, correct-looking, weeks earlier.
	//
	//The rule from the last time this happened was "a count and the thing it counts must
	//come from ONE decision", and this is what it costs to apply that to two of three sites:
	//there is now exactly one answer, `wantsBack`, and every count and every write reads it.
	size_t interiorParts = 0, interiorBacks = 0;

	for (size_t i = 0; i < model.parts.size(); i++)
	{
		if (model.parts[i].name.find("INTERIOR") == std::string::npos)
		{
			continue;
		}

		interiorParts++;

		if (wantsBack[i])
		{
			interiorBacks++;
		}
	}

	const size_t interiorTotal = interiorParts + interiorBacks;
	//THE SUSPENSION HANGS OFF BODY, AND TWO ATTEMPTS TO MOVE IT HAVE NOW FAILED.
	//
	//1. Under HUB_xx. The whole front assembly swung with the steering, because HUB_xx
	//   steers and everything beneath it goes along.
	//2. As a top-level SUSP_xx, a sibling of the hub at the same position - which is
	//   exactly what every stock car does. Checked directly: the abarth 595, the M3 E30,
	//   the 458 and the 1M have NO HUB NODE AT ALL, and each puts WHEEL_xx and SUSP_xx
	//   side by side, both translated to the hub. It still turned with the wheels.
	//
	//(An older note here claimed the HUB layout WAS the stock one, "read off the abarth
	//595". It is not, and that mistake is what sent attempt 1 into the ditch.)
	//
	//So AC drives SUSP_xx with the wheel wherever it is hung, and the node is not the
	//problem. THE MESH IS. Kunos put only the outboard parts on SUSP_xx - upright, hub,
	//the outer end of the wishbone - and leave the inboard structure on the body, where it
	//belongs. Automation hands over ONE rigid assembly: wishbones, spring, damper and
	//anti-roll bar together, inboard mounts included. No node placement can make half of
	//that follow the wheel and half stay put.
	//
	//Moving it therefore means SPLITTING the assembly - outboard chunks onto SUSP_xx,
	//inboard ones left on BODY - which needs a rule for telling them apart, most likely
	//distance from the hub. Until then BODY is the least wrong answer: the arms stand
	//still instead of steering, at the cost of never rising with the wheel.
	//
	//What that costs elsewhere: CM's "$SuspensionMeshes = mesh:yes & parent:$Suspension &
	//!parent:$Wheels" matches nothing, so the arms keep full weight at LOD B and survive
	//LOD D, which would otherwise remove them by name.
	size_t suspParts = 0;
	int suspArmNodes = 0;

	for (int c = 0; c < 4; c++)
	{
		suspParts += model.susp[c].size();

		//EACH CORNER'S SWINGING HALF IS ONE CHILD OF BODY, not several - see
		//SplitSuspensionForTravel. The parts under it are the node's children, not BODY's.
		if (!model.suspArm[c].empty())
		{
			suspArmNodes++;
		}

		//And its coilover's nodes, one each for the parts that were found - see SplitCoilover
		suspArmNodes += (model.coilTop[c].empty() ? 0 : 1)
			+ (model.coilBottom[c].empty() ? 0 : 1)
			+ (model.coilSpring[c].empty() ? 0 : 1);
	}

	const bool haveCockpit = interiorParts > 0;

	//THE ROOT IS WRITTEN HERE, not earlier, because its child count now depends on whether
	//this car has an interior. Nothing is written to the file between the two, so moving it
	//down past the counting costs nothing and keeps the count next to what it counts.
	//
	//BODY, four HUBs, four DISCs, four SUSPs, then STEER_HR and STEER_LR - and COCKPIT_HR
	//too when there is one. Miscount this and every node after it is read at the wrong
	//offset.
	//The two STEER nodes are emitted for a car that has a WHEEL as well as for one that only
	//knows where the driver's eye is - a car can have one without the other.
	const bool haveSteerNodes = geometry.driverEyeKnown || !steerParts.empty();

	WriteDummy(out, "FBX: model.fbx",
		13 + (haveSteerNodes ? 2 : 0) + (haveCockpit ? 1 : 0) + propCount,
		0.0f, 0.0f, 0.0f);

	//COCKPIT_HR IS A SIBLING OF BODY, NOT A CHILD, which is why the interior comes out of
	//BODY's count without a matching +1 for the cockpit node.
	//
	//Measured across 55 stock Kunos cars: COCKPIT_HR is a direct child of the root in 55 of
	//55. They have no single BODY container at all - GEO_Body, A_Chassis, COCKPIT_HR, HUB_*
	//and SUSP_* are all top level. We were nesting it one level deeper than any of them.
	//
	//It matters because Content Manager's LOD rules address the interior through the
	//hierarchy - "mergeParents: COCKPIT_HR", "$InteriorMeshes = parent:COCKPIT_HR", and a
	//rename of COCKPIT_HR to COCKPIT_LR followed by removing COCKPIT_LR. LOD C is meant to
	//drop the interior outright (a stock LOD C is under ten thousand triangles in total) and
	//instead ours sailed through it undecimated at 64,502, making LOD C nearly twice LOD B.
	//
	//bodyShiftZ puts the axle midpoint on the origin. Nearly always zero; see where it is
	//computed for the car that needed it.
	//The steering wheel and its back copy leave BODY's count with it. Miscounting here is the
	//failure the comment above warns about - BODY promising more children than it writes, and
	//the reader walking off the end of the file.
	size_t steerOwed = 0;

	for (size_t k = 0; k < steerParts.size(); k++)
	{
		steerOwed += (size_t)1 + (size_t)wantsBack[steerParts[k]];
	}

	//And every other named prop leaves BODY's count the same way.
	size_t propOwed = 0;

	for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
	{
		for (size_t k = 0; k < propParts[p].size(); k++)
		{
			propOwed += (size_t)1 + (size_t)wantsBack[propParts[p][k]];
		}
	}

	WriteDummy(out, "BODY",
		(int)(model.parts.size() + backCopies + suspParts - interiorTotal
			- steerOwed - propOwed) + suspArmNodes,
		0.0f, bodyOffsetY, geometry.bodyShiftZ);

	for (int pass = 0; pass < 2; pass++)
	{
	//The exterior first, then everything else BODY owns, and only then the cockpit
	if (pass == 1)
	{
		//THE SUSPENSION MOVED UP TO HERE, and it had to. It is one of BODY's children, and
		//BODY's children must all be written before a SIBLING of BODY starts - so the moment
		//COCKPIT_HR stopped being a child, anything still owed to BODY had to come first.
		//It used to sit below this loop, which was harmless only while the cockpit was
		//inside BODY too. Order among BODY's own children does not matter; order between
		//BODY's children and BODY's siblings is the whole structure.
		//
		//In the body's own space, so BODY's lift carries it with everything else.
		for (int c = 0; c < 4; c++)
		{
			for (size_t w = 0; w < model.susp[c].size(); w++)
			{
				//uv0: suspension is never stamped, so there is no second set to choose
				WriteRealMesh(out, model.susp[c][w], false, 0.0f, 0.0f, 1.0f, 1.0f);
			}
		}

		//AND THE HALF THAT SWINGS, each corner under a node of its own at the pivot. The script
		//in extension/suspension.lua turns these; a car without CSP simply sees them standing
		//where they always stood, because the node's own transform is the resting pose.
		static const char* suspArmNames[4] =
			{ "SUSPARM_LF", "SUSPARM_RF", "SUSPARM_LR", "SUSPARM_RR" };

		for (int c = 0; c < 4; c++)
		{
			if (model.suspArm[c].empty())
			{
				continue;
			}

			WriteDummy(out, suspArmNames[c], (int)model.suspArm[c].size(),
				model.suspArmPivot[c][0], model.suspArmPivot[c][1], model.suspArmPivot[c][2]);

			for (size_t w = 0; w < model.suspArm[c].size(); w++)
			{
				WriteRealMesh(out, model.suspArm[c][w], false, 0.0f, 0.0f, 1.0f, 1.0f);
			}
		}

		//AND EACH COILOVER, in three nodes whose local Y runs up it - see SplitCoilover. The
		//script aims the two halves at each other and scales the spring between them; without
		//CSP each node's own transform is the resting pose, so the car looks as it always did.
		//The parts arrive in the body's space and go into each node's frame here, the way the
		//steering wheel does: shift to the node, then express along its axes.
		static const char* coilNames[3][4] =
		{
			{ "COILTOP_LF", "COILTOP_RF", "COILTOP_LR", "COILTOP_RR" },
			{ "COILBOT_LF", "COILBOT_RF", "COILBOT_LR", "COILBOT_RR" },
			{ "SPRING_LF", "SPRING_RF", "SPRING_LR", "SPRING_RR" }
		};

		for (int c = 0; c < 4; c++)
		{
			const std::vector<AuExpKn5::MeshPart>* sets[3] =
				{ &model.coilTop[c], &model.coilBottom[c], &model.coilSpring[c] };
			const float* at[3] =
				{ model.coilTopAt[c], model.coilBottomAt[c], model.coilSpringAt[c] };

			for (int k = 0; k < 3; k++)
			{
				if (sets[k]->empty())
				{
					continue;
				}

				WriteTurningDummy(out, coilNames[k][c], (int)sets[k]->size(),
					model.coilX[c], model.coilY[c], model.coilZ[c], at[k][0], at[k][1], at[k][2]);

				for (size_t w = 0; w < sets[k]->size(); w++)
				{
					AuExpKn5::MeshPart piece = (*sets[k])[w];
					RebaseIntoFrame(piece, at[k], model.coilX[c], model.coilY[c], model.coilZ[c]);
					WriteRealMesh(out, piece, false, 0.0f, 0.0f, 1.0f, 1.0f);
				}
			}
		}

		if (!haveCockpit)
		{
			break;
		}

		//IT CARRIES BODY'S OWN TRANSFORM. The interior vertices are in the body's space and
		//used to inherit this lift by being BODY's children; out here it has to be applied
		//explicitly or the whole interior drops back to Automation's ground plane.
		WriteDummy(out, "COCKPIT_HR", (int)interiorTotal,
			0.0f, bodyOffsetY, geometry.bodyShiftZ);
	}

	for (size_t i = 0; i < model.parts.size(); i++)
	{
		//Written later, under its own node - every part of the fixture, not just one.
		{
			bool isSteer = false;

			for (size_t k = 0; k < steerParts.size() && !isSteer; k++)
			{
				isSteer = (steerParts[k] == (int)i);
			}

			if (isSteer)
			{
				continue;
			}
		}

		//As are the gauges and spinners.
		{
			bool isProp = false;

			for (int p = 0; p < AuExpKn5::PropSlotCount && !isProp; p++)
			{
				for (size_t k = 0; k < propParts[p].size() && !isProp; k++)
				{
					isProp = (propParts[p][k] == (int)i);
				}
			}

			if (isProp)
			{
				continue;
			}
		}

		const bool interior = model.parts[i].name.find("INTERIOR") != std::string::npos;

		if (interior != (pass == 1))
		{
			continue;
		}

		const AuExpKn5::Material& partMaterial = model.materials[model.parts[i].material];

		//A mesh that is mostly cut away must not cast a shadow.
		//
		//AC's shadow pass does not sample the texture. Measured: ksAlphaRef at 84 removes a
		//car's shadow completely, while 0.5 and 0 both leave it solid - so the comparison is
		//against a constant and no per-texel cutout can ever reach it. A lettering plane that
		//is 92% transparent therefore casts a full rectangle on the ground.
		//
		//castShadows is the only lever and it is all or nothing per mesh, which is why this
		//is thresholded rather than applied to anything with a mask. The body cuts 9% of
		//itself, so it keeps its shadow and one aperture casts wrongly; a decal cuts 92%, so
		//losing its shadow is plainly the better trade. Kunos use the same flag on 38 of the
		//abarth's 180 meshes.
		const bool mostlyCutAway = partMaterial.maskTotalPixels > 0
			&& (float)partMaterial.maskCutPixels > 0.5f * (float)partMaterial.maskTotalPixels;

		WriteRealMesh(out, model.parts[i], useStamp[model.parts[i].material] != 0,
			partMaterial.cropU0, partMaterial.cropV0, partMaterial.cropU1, partMaterial.cropV1,
			!mostlyCutAway);

		//Glass is excluded whatever Automation says. A second copy of a window is a second
		//transparent surface in the same place, so the tint doubles and the glass reads as
		//opaque - and double-sided glass is known to misbehave in AC in its own right.
		//...and neither is a mesh that is already closed. Decided above, in the same pass
		//that counted them, so the count and the writes cannot drift apart.
		if (wantsBack[i])
		{
			const AuExpKn5::MeshPart back = FlipPart(model.parts[i]);

			//The back copy never casts a shadow.
			//
			//It sits a millimetre behind the front face, so if it casts too the panel is
			//shadowed by its own duplicate - shadow acne, which draws exactly the dark
			//streaks and contour lines this was meant to cure. Sinking it further only
			//moves the artefact; not casting removes it. Nothing is lost either, because
			//the front face is already casting the shadow for that surface.
			WriteRealMesh(out, back, useStamp[model.parts[i].material] != 0,
				partMaterial.cropU0, partMaterial.cropV0, partMaterial.cropU1, partMaterial.cropV1,
				false);
		}
	}
	}

	const char* wheelNames[4] = { "WHEEL_LF", "WHEEL_RF", "WHEEL_LR", "WHEEL_RR" };
	const char* meshNames[4] = { "WHEEL_LF_MESH", "WHEEL_RF_MESH", "WHEEL_LR_MESH", "WHEEL_RR_MESH" };
	const char* suspNames[4] = { "SUSP_LF", "SUSP_RF", "SUSP_LR", "SUSP_RR" };

	const float wheelX[4] = { halfTrackFront, -halfTrackFront, halfTrackRear, -halfTrackRear };
	const float wheelZ[4] = { frontAxleZ, frontAxleZ, rearAxleZ, rearAxleZ };
	const float wheelY[4] = { radiusFront, radiusFront, radiusRear, radiusRear };
	const float wheelR[4] = { radiusFront, radiusFront, radiusRear, radiusRear };
	const float wheelW[4] = { widthFront, widthFront, widthRear, widthRear };

	//A HUB per corner, with the wheel hanging off it.
	//
	//THE NOTE THAT USED TO BE HERE WAS WRONG. It claimed this layout was read off the abarth
	//595, with SUSP_xx as a child of HUB_xx. Checked again against the models themselves:
	//the abarth, the M3 E30, the 458 and the 1M have **no HUB node at all**. Every one of
	//them puts WHEEL_xx and SUSP_xx side by side at the top level, both translated to the
	//same hub position:
	//
	//    WHEEL_LF   T = 0.697, 0.296, 0.788      SUSP_LF   T = 0.697, 0.296, 0.788
	//
	//That mistake is why hanging the arms off HUB_xx made the whole front assembly swing
	//with the steering, and why they were parked on BODY instead - standing still rather
	//than steering, at the cost of never moving with the wheel.
	//
	//HUB_xx stays because the wheels work and there is no reason to disturb them. See the
	//note above BODY for where the suspension goes and why it is not here.
	const char* hubNames[4] = { "HUB_LF", "HUB_RF", "HUB_LR", "HUB_RR" };

	for (int i = 0; i < 4; i++)
	{
		//THE DISC KEEPS A NODE OF ITS OWN, BECAUSE IT DOES STILL HAVE TO TURN.
		//
		//Moving all the brake hardware to SUSP_xx would have stopped the disc rotating with
		//the wheel, which is wrong - only the CALIPER should stay put. The stock cars have
		//three nodes a corner, not two, and the disc has its own:
		//
		//    WHEEL_LF   tyre and rim        spins
		//    DISC_LF    the rotor           spins, and AC glows it from brake temperature
		//    SUSP_LF    upright and caliper does not spin
		//
		//confirmed on the abarth 595 and the 458. DISC_xx is also the name Content Manager's
		//LOD generator looks for - its $Brakes is "DISC_LF, DISC_RF, DISC_LR, DISC_RR" - so
		//this makes that rule match as well, which it never did before.
		//
		//THE BRAKE HARDWARE GOES UNDER SUSP_xx, BECAUSE WHEEL_xx SPINS.
		//
		//All five kinds of corner mesh used to hang off WHEEL_xx together, which meant the
		//CALIPER rotated with the road wheel - it swept round through the spokes, and on the
		//test car looked exactly like a caliper clipping through the rim. A disc gets away
		//with it, being round; a caliper does not.
		//
		//Kunos split them, and this is the layout measured off the M3 E30:
		//
		//    WHEEL_LF   TYRE_LF, RIM_LF, RIM_BLUR_LF
		//    SUSP_LF    g_SUSP_LF_Hub, frontArmL, steerL
		//
		//so the brake hardware sits with the upright. SUSP_xx is carried by the hub and does
		//not spin, which is what a caliper wants: it follows steering and travel and stays
		//put relative to the upright. That is also why the SUSPENSION ARMS cannot live there
		//- see the note above BODY - and the two are not the same case.
		const bool realWheel = !model.wheels[i].empty();

		//The names CaptureWheels gave them: F_/R_ then TYRE, RIM, HUB, DISC, CALIPER
		//
		//THE HUB TURNS WITH THE DISC. Automation's HUB is not the upright Kunos calls a hub:
		//measured on six cars it is round, centred on the axle and 0.51 to 0.53 of the disc's
		//radius every time - the disc's hat and the hub flange - plus a nut a sixth of the
		//radius. Both spin on a real car. On SUSP_xx they stood still while the wheel and
		//its lug nuts went round them, and that - not the 3 mm the rotor was off centre - is
		//what "the brake disc doesn't spin around its centre" was (reported 2026-09-22,
		//still there 2026-09-26 after the rotor was recentred). Only the CALIPER stays put.
		//This rule and the one where DISC_xx is written must agree, or the child counts do
		//not match what follows.
		auto isDisc = [](const std::string& n)
		{
			return n.find("DISC") != std::string::npos
				|| n.find("HUB") != std::string::npos;
		};

		auto isCorner = [](const std::string& n)
		{
			return n.find("CALIPER") != std::string::npos;
		};

		int wheelKids = 0, discKids = 0, cornerKids = 0;

		for (size_t w = 0; w < model.wheels[i].size(); w++)
		{
			const std::string& n = model.wheels[i][w].name;

			if (isDisc(n))
			{
				discKids++;
			}
			else if (isCorner(n))
			{
				cornerKids++;
			}
			else
			{
				wheelKids++;
			}
		}

		//Either way the counts have to match what actually follows or every node after this
		//is read at the wrong offset
		//ONLY the wheel hangs off the hub. DISC_xx and SUSP_xx are written at the top level
		//further down - see the note there.
		WriteDummy(out, hubNames[i], 1, wheelX[i], wheelY[i], wheelZ[i]);

		//A CAR WITH NO WHEELS GETS NO WHEELS. The cylinders are a stand-in for wheels the
		//user chose not to export, not a stand-in for wheels that do not exist - and on a
		//hovercar they came out as four grey drums floating beside the body.
		const bool drawCylinders = !realWheel && !model.wheelsRequested;

		WriteDummy(out, wheelNames[i],
			realWheel ? wheelKids : (drawCylinders ? 1 : 0),
			0.0f, 0.0f, 0.0f);

		if (realWheel)
		{
			for (size_t w = 0; w < model.wheels[i].size(); w++)
			{
				const std::string& n = model.wheels[i][w].name;

				if (isDisc(n) || isCorner(n))
				{
					continue;
				}

				//uv0 always: a wheel is never stamped, so there is no second set to choose
				WriteRealMesh(out, model.wheels[i][w], false, 0.0f, 0.0f, 1.0f, 1.0f);
			}
		}
		else if (drawCylinders)
		{
			WriteWheelMesh(out, meshNames[i], wheelR[i], wheelW[i]);
		}

	}

	//DISC_xx AND SUSP_xx GO AT THE TOP LEVEL, EACH CARRYING THE HUB POSITION.
	//
	//They were written as children of HUB_xx at the origin, which flung the disc right out
	//past the wheel: AC writes an ABSOLUTE transform to these two, so under a parent that
	//already carries the corner's position the offset lands twice. WHEEL_xx survives the
	//same nesting - whatever AC does to it composes rather than replaces - but the brake
	//nodes do not.
	//
	//The stock layout has no hub node at all and all three side by side, each translated to
	//the corner. Measured on the abarth 595:
	//
	//    SUSP_LF   0.697, 0.296, 0.788
	//    DISC_LF   0.697, 0.296, 0.788
	//    WHEEL_LF  0.697, 0.296, 0.788
	//
	//so this now matches, with HUB_xx kept only for the wheel it is known to work for.
	{
		static const char* discNodeNames[4] =
			{ "DISC_LF", "DISC_RF", "DISC_LR", "DISC_RR" };

		//The same split as the counting pass above: the hub turns with the disc
		auto isDiscMesh = [](const std::string& n)
		{
			return n.find("DISC") != std::string::npos
				|| n.find("HUB") != std::string::npos;
		};

		auto isCornerMesh = [](const std::string& n)
		{
			return n.find("CALIPER") != std::string::npos;
		};

		for (int i = 0; i < 4; i++)
		{
			int discKids = 0, cornerKids = 0;

			for (size_t w = 0; w < model.wheels[i].size(); w++)
			{
				if (isDiscMesh(model.wheels[i][w].name)) discKids++;
				else if (isCornerMesh(model.wheels[i][w].name)) cornerKids++;
			}

			WriteDummy(out, discNodeNames[i], discKids, wheelX[i], wheelY[i], wheelZ[i]);

			for (size_t w = 0; w < model.wheels[i].size(); w++)
			{
				if (isDiscMesh(model.wheels[i][w].name))
				{
					WriteRealMesh(out, model.wheels[i][w], false, 0.0f, 0.0f, 1.0f, 1.0f);
				}
			}

			WriteDummy(out, suspNames[i], cornerKids, wheelX[i], wheelY[i], wheelZ[i]);

			for (size_t w = 0; w < model.wheels[i].size(); w++)
			{
				if (isCornerMesh(model.wheels[i][w].name))
				{
					WriteRealMesh(out, model.wheels[i][w], false, 0.0f, 0.0f, 1.0f, 1.0f);
				}
			}
		}
	}

	//The steering node, which is what AC puts the driver's hands on.
	//
	//Without it AC has no anchor and falls back to a default pose - which is why the driver
	//sat wrong, and why almost every stock car has POSITION=0,0,0 in driver3d.ini: the base
	//placement comes from HERE and that setting is only an offset from it.
	//
	//No geometry hangs off it. A steering wheel cannot be identified reliably - people use
	//fixtures that are not wheels, wheels that are not round, and build one wheel from
	//several fixtures - so the node is emitted empty. The driver is placed correctly and
	//the wheel simply does not turn, which is a far better trade than guessing wrong.
	//
	//The eye to wheel offset is approximate and the one guessed number here. Forward and
	//slightly inboard of the eye, a touch lower: on the abarth STEER_HR sits at
	//(0.331, 0.965, -0.068) with the driver's eye at much the same height.
	if (haveSteerNodes)
	{
		//WHERE THE NODE GOES, and the guess is now only the fallback.
		//
		//When the car names a steering fixture the node sits at THAT WHEEL'S OWN CENTRE, which
		//is the only place it can turn about convincingly. The eye-relative estimate below is
		//kept for a car that has no marker: the driver still needs an anchor, and a node in
		//roughly the right place with nothing hanging off it is what the exporter did before.
		float steerX = geometry.driverEyeX * 0.85f;
		float steerY = geometry.driverEyeY - 0.02f;
		//driverEyeZ already carries bodyShiftZ, so nothing is added here
		float steerZ = geometry.driverEyeZ + 0.20f;

		if (!steerParts.empty())
		{
			//IT IS A SIBLING OF BODY, so it has to apply BODY's own transform itself - the
			//same reason COCKPIT_HR carries it explicitly a few lines up. The part's vertices
			//are in BODY's space; this node is not.
			steerX = steerCx;
			steerY = steerCy + bodyOffsetY;
			steerZ = steerCz + geometry.bodyShiftZ;
		}

		int steerChildren = 0;

		for (size_t k = 0; k < steerParts.size(); k++)
		{
			steerChildren += 1 + (int)wantsBack[steerParts[k]];
		}

		//ORIENTED SO ITS LOCAL Z IS THE AXIS THE MARKER NAMED.
		//
		//AC turns the node about its local Z (measured off the fleet - every stock STEER_HR has
		//its Z down the steering column). Writing an identity basis therefore turned every part
		//about the WORLD Z whatever the fixture's own orientation was, which is the reported
		//"every single one is on the wrong axis".
		//
		//The marker names the axis in the CAR's space and in BeamNG's convention, so it is
		//mapped across and then leaned onto the fixture's own nearest axis for the rake of the
		//column. See MarkerAxisToCar for how both conventions were measured.
		float steerAxisVec[3] = { 0.0f, 0.0f, 1.0f };

		{
			const int pick = (geometry.steerAxis >= 1 && geometry.steerAxis <= 3)
				? geometry.steerAxis - 1 : 1;

			MarkerAxisToCar(pick, steerAxisVec);

			if (!steerParts.empty())
			{
				SnapAxisToFixture(model.parts[steerParts[0]].axis, steerAxisVec);
			}
		}

		//RAKED, because a steering column is not horizontal and the fixture matrix cannot say
		//so: an INTERIOR fixture is conformed by Automation before it is handed over, so its
		//matrix is identity. Printed into the geometry report to be sure - the steering wheel's
		//derived basis came back exactly 1,0,0 / 0,1,0 / 0,0,1 while the exhaust, an exterior
		//fixture, gets a real direction out of the same code.
		//
		//A rake is a tilt in the car's fore-and-aft vertical plane, so it turns the axis about
		//the LATERAL one. The sign is settled by the model rather than by guessing at
		//Automation's convention: the node sits at the mount and its geometry runs from -0.055
		//to +0.417 along the axis, so the axis points from the wheel FORWARD down the column -
		//and a column that goes forward goes DOWN. Hence the tilt drops the far end.
		//ONLY WHEN THERE WAS NOTHING TO RECOVER. A conformed INTERIOR fixture arrives with an
		//identity matrix and the rake has to come from the fixture list; an EXTERIOR one carries
		//its real orientation, SnapAxisToFixture has already leaned the axis onto it, and adding
		//the rake on top would tilt it twice. A moving part is not always inside the car - an
		//exposed wheel, a fan, an aerial - so this asks rather than assumes.
		bool basisIsIdentity = false;

		if (!steerParts.empty())
		{
			const float (*axis)[3] = model.parts[steerParts[0]].axis;

			basisIsIdentity =
				fabsf(axis[0][0] - 1.0f) < 1e-4f && fabsf(axis[0][1]) < 1e-4f
				&& fabsf(axis[0][2]) < 1e-4f && fabsf(axis[1][0]) < 1e-4f
				&& fabsf(axis[1][1] - 1.0f) < 1e-4f && fabsf(axis[1][2]) < 1e-4f
				&& fabsf(axis[2][0]) < 1e-4f && fabsf(axis[2][1]) < 1e-4f
				&& fabsf(axis[2][2] - 1.0f) < 1e-4f;
		}

		if (geometry.steerRake != 0.0f && !steerParts.empty() && basisIsIdentity)
		{
			const float rake = fabsf(geometry.steerRake) * 3.14159265f / 180.0f;
			const float c = cosf(rake), s = sinf(rake);

			//About the lateral axis: y picks up -sin, z keeps cos.
			const float y = steerAxisVec[1] * c - steerAxisVec[2] * s;
			const float z = steerAxisVec[1] * s + steerAxisVec[2] * c;

			steerAxisVec[1] = y;
			steerAxisVec[2] = z;
		}

		//AC TURNS THE WHEEL AGAINST THE MAPPED AXIS. Reported directly - with the mapping
		//untouched the wheel went the wrong way - and it is its own sign rather than the gauges',
		//which the speedo settles the other way in MarkerAxisToCar.
		for (int k = 0; k < 3; k++)
		{
			steerAxisVec[k] = -steerAxisVec[k];
		}

		//STEER_SIGN IS NOT APPLIED, because the marker's sign is already in the answer.
		//
		//The map from BeamNG's axes to ours is a proper rotation with rows of differing sign -
		//marker Y comes over as (0,0,-1), marker Z as (0,+1,0) - so a marker that names a
		//NEGATIVE rotation about one axis is not the same as a positive one about another, and
		//the mapping carries that already. Negating on top of it flipped the answer back.
		//
		//Reported on the car that steers backwards on purpose: its marker reads -1.0 about Z,
		//and with the negation applied the wheel came out turning the ORDINARY way. The gauge
		//car cannot tell the difference either way - its marker is +1.0, so this branch never
		//fired there - which is why only one car ever showed it.
		//
		//`STEER_SIGN` is still carried over the channel; nothing reads it now.

		//WHERE AUTOMATION PUT IT. steerC* is the pivot the GEOMETRY is rebased against and
		//steerX/Y/Z is where the NODE goes - the same point with BODY's offsets added - so both
		//move together or the wheel is drawn offset from the node carrying it.
		if (geometry.steerPivotKnown && !steerParts.empty())
		{
			std::vector<const AuExpKn5::MeshPart*> wheelPieces;

			for (size_t k = 0; k < steerParts.size(); k++)
			{
				wheelPieces.push_back(&model.parts[steerParts[k]]);
			}

			float mount[3];
			FixturePivotToBody(geometry, bodyOffsetY,
				geometry.steerPivotX, geometry.steerPivotY, geometry.steerPivotZ,
				geometry.steerMeshX, geometry.steerMeshY, geometry.steerMeshZ,
				wheelPieces, mount,
				&geometry.steerPivotFromMesh, &geometry.steerPivotMiss);

			steerCx = mount[0];
			steerCy = mount[1];
			steerCz = mount[2];

			steerX = steerCx;
			steerY = steerCy + bodyOffsetY;
			steerZ = steerCz + geometry.bodyShiftZ;
		}

		float sx[3], sy[3], sz[3];
		FrameAboutZ(steerAxisVec, sx, sy, sz);

		WriteTurningDummy(out, "STEER_HR", steerChildren, sx, sy, sz,
			steerX, steerY, steerZ);

		for (size_t k = 0; k < steerParts.size(); k++)
		{
			//MOVED TO BE RELATIVE TO THE NODE, or it would be drawn a car's length away: the
			//vertices are in BODY's space and this node already carries that position.
			AuExpKn5::MeshPart wheel = model.parts[steerParts[k]];

			//Into the node's own frame, not merely shifted to it: the node is rotated now, so
			//geometry left in body space would be drawn at the wrong angle.
			const float pivot[3] = { steerCx, steerCy, steerCz };
			RebaseIntoFrame(wheel, pivot, sx, sy, sz);

			//Named like the wheels are - WHEEL_LF carries WHEEL_LF_MESH - so the node AC looks
			//for and the geometry under it are not competing for one name. Numbered when the
			//fixture has more than one piece, because two meshes cannot share a name either.
			char label[64];
			sprintf_s(label, "STEER_HR_MESH_%d", (int)k);
			wheel.name = (steerParts.size() == 1) ? "STEER_HR_MESH" : label;

			const AuExpKn5::Material& wheelMaterial = model.materials[wheel.material];

			//The same shadow rules as the body's parts: a mostly cut-away mesh casts none,
			//and the back copy never does - see the note where those are written.
			const bool mostlyCutAway = wheelMaterial.maskTotalPixels > 0
				&& (float)wheelMaterial.maskCutPixels > 0.5f * (float)wheelMaterial.maskTotalPixels;

			WriteRealMesh(out, wheel, useStamp[wheel.material] != 0,
				wheelMaterial.cropU0, wheelMaterial.cropV0,
				wheelMaterial.cropU1, wheelMaterial.cropV1, !mostlyCutAway);

			if (wantsBack[steerParts[k]])
			{
				const AuExpKn5::MeshPart back = FlipPart(wheel);

				WriteRealMesh(out, back, useStamp[wheel.material] != 0,
					wheelMaterial.cropU0, wheelMaterial.cropV0,
					wheelMaterial.cropU1, wheelMaterial.cropV1, false);
			}
		}

		WriteTurningDummy(out, "STEER_LR", 0, sx, sy, sz, steerX, steerY, steerZ);
	}

	//THE GAUGE NEEDLES AND THE SPINNERS, each on its own node.
	//
	//Siblings of BODY, like the steering wheel, so AC can turn one without turning the car -
	//and counted into the root's children above, not BODY's. The node sits at the fixture's own
	//origin and the geometry is rebased onto it, so the needle pivots at its spindle.
	//
	//Written OUTSIDE the steering block on purpose: a car can carry a tachometer without
	//carrying a steering wheel, and the counts above already treat the two separately.
	for (int p = 0; p < AuExpKn5::PropSlotCount; p++)
	{
		if (propParts[p].empty())
		{
			continue;
		}

		int children = 0;

		for (size_t k = 0; k < propParts[p].size(); k++)
		{
			children += 1 + (int)wantsBack[propParts[p][k]];
		}

		//BODY's transform applied here, because this node is a sibling of BODY rather than one
		//of its children - the same reason COCKPIT_HR and STEER_HR carry it explicitly.
		//Same orientation problem as the steering wheel, same answer.
		float axisVec[3] = { 0.0f, 0.0f, 1.0f };
		{
			const int pick = (geometry.propAxis[p] >= 1 && geometry.propAxis[p] <= 3)
				? geometry.propAxis[p] - 1 : 1;

			MarkerAxisToCar(pick, axisVec);

			//A HINGE IS MEASURED FROM THE PANEL, not taken from the marker - see
				//HingeAxisOfPanel for why the marker cannot say which edge it is. The mapped
				//axis stays as the fallback for anything that is not a flat panel.
				const bool hingedPanel =
					strncmp(AuExpKn5::PropSlots[p].key, "PROP_PBRAKE", 11) == 0;

				if (hingedPanel && !propParts[p].empty())
				{
					std::vector<const AuExpKn5::MeshPart*> panel;

					for (size_t k = 0; k < propParts[p].size(); k++)
					{
						panel.push_back(&model.parts[propParts[p][k]]);
					}

					float hinge[3], extents[3], facing[3];

					if (HingeAxisOfPanel(panel, hinge, extents, facing))
					{
						axisVec[0] = hinge[0];
						axisVec[1] = hinge[1];
						axisVec[2] = hinge[2];

						geometry.propAxisTilted[p] = 3;
						geometry.propPanel[p][0] = extents[0];
						geometry.propPanel[p][1] = extents[1];
						geometry.propPanel[p][2] = extents[2];

						//POINTED OUTWARDS, away from the middle of the car, before the leaf turns:
						//a positive slide in the marker pushes along this, IN THE LEAF'S OWN
						//TURNING FRAME - see extension/handbrake.lua. As the leaf swings a quarter
						//turn the push swings with it and runs along the bus, so the two halves of
						//a pair, turning opposite ways, travel apart to the frame. That is how
						//BeamNG does it: the leaves turn in place and the move carries them to the
						//edges. Pushing INWARDS in the car's own axes, as this did first, only
						//pulled every leaf 0.2 m into the bus and left it standing in the doorway.
						//
						//Which way is out depends on which side the door is on, so it comes from
						//where the part SITS, not from the panel, whose normal could face either
						//way out of the decomposition.
						float centre[3] = { 0.0f, 0.0f, 0.0f };

						if (PartsCentre(panel, centre))
						{
							if (facing[0] * centre[0] + facing[2] * centre[2] < 0.0f)
							{
								facing[0] = -facing[0];
								facing[1] = -facing[1];
								facing[2] = -facing[2];
							}
						}

						geometry.propPanelNormal[p][0] = facing[0];
						geometry.propPanelNormal[p][1] = facing[1];
						geometry.propPanelNormal[p][2] = facing[2];
					}
				}

				if (!propParts[p].empty() && !hingedPanel)
				{
				const float (*basis)[3] = model.parts[propParts[p][0]].axis;

				const bool identity =
					fabsf(basis[0][0] - 1.0f) < 1e-4f && fabsf(basis[0][1]) < 1e-4f
					&& fabsf(basis[0][2]) < 1e-4f && fabsf(basis[1][0]) < 1e-4f
					&& fabsf(basis[1][1] - 1.0f) < 1e-4f && fabsf(basis[1][2]) < 1e-4f
					&& fabsf(basis[2][0]) < 1e-4f && fabsf(basis[2][1]) < 1e-4f
					&& fabsf(basis[2][2] - 1.0f) < 1e-4f;

				if (identity)
				{
					//Nothing in the matrix; the fixture list's rotation is the orientation
					std::vector<const AuExpKn5::MeshPart*> pieces;

					for (size_t k = 0; k < propParts[p].size(); k++)
					{
						pieces.push_back(&model.parts[propParts[p][k]]);
					}

					//Measured from the mesh only for a needle or a spinner - see the function.
					//
					//A DOOR IS FLAT AND MUST NOT TURN ABOUT ITS FACE. That rule is right for a
					//needle and a fan blade, whose axis IS their normal, and exactly wrong for
					//a hinged panel: a bus door came out spinning in its own plane - reported
					//as opening "sideways, not outside or inside" - because its face normal
					//points out through the doorway. A hinge is an edge, not a face, so the
					//parking brake's parts keep the axis their marker named.
					const bool flatTurnsAboutNormal =
						strcmp(AuExpKn5::PropSlots[p].object, "ACTIVE_WING") != 0
						&& strncmp(AuExpKn5::PropSlots[p].key, "PROP_PBRAKE", 11) != 0;

					geometry.propAxisTilted[p] = TiltAxisByFixtureRotation(geometry.propRot[p],
						pieces, flatTurnsAboutNormal, axisVec);
				}
				else
				{
					SnapAxisToFixture(basis, axisVec);
				}
			}

			geometry.propAxisUsed[p][0] = axisVec[0];
			geometry.propAxisUsed[p][1] = axisVec[1];
			geometry.propAxisUsed[p][2] = axisVec[2];
		}

		//THE HUB, NOT THE MIDDLE OF THE BLADE - Automation's own placement for the fixture.
		if (geometry.propPivotKnown[p])
		{
			std::vector<const AuExpKn5::MeshPart*> propPieces;

			for (size_t k = 0; k < propParts[p].size(); k++)
			{
				propPieces.push_back(&model.parts[propParts[p][k]]);
			}

			FixturePivotToBody(geometry, bodyOffsetY,
				geometry.propPivotX[p], geometry.propPivotY[p], geometry.propPivotZ[p],
				geometry.propMeshX[p], geometry.propMeshY[p], geometry.propMeshZ[p],
				propPieces, propPivot[p],
				&geometry.propPivotFromMesh[p], &geometry.propPivotMiss[p]);
		}

		float px3[3], py3[3], pz3[3];
		FrameAboutZ(axisVec, px3, py3, pz3);

		const float nodeAt[3] = {
			propPivot[p][0],
			propPivot[p][1] + bodyOffsetY,
			propPivot[p][2] + geometry.bodyShiftZ
		};

		WriteTurningDummy(out, AuExpKn5::PropSlots[p].object, children, px3, py3, pz3,
			nodeAt[0], nodeAt[1], nodeAt[2]);

		//AND ITS ANIMATION, if this is a part that holds a position rather than turning forever.
		//Written here and only here: every keyframe carries the node's whole local transform, so
		//the file cannot be produced anywhere that does not already know the basis and the pivot.
		//
		//Beside the model in `animations/`, which is where AC looks. wing_animations.ini names
		//this file, and a car whose ini names one that is not there does not load - so the ini is
		//written by the script only for a marker that reaches this point.
		if (geometry.propSwing[p] != 0.0f)
		{
			std::wstring animDir(fullFilename);
			const size_t cut = animDir.find_last_of(L"\\/");

			animDir = (cut == std::wstring::npos) ? L"animations" : animDir.substr(0, cut) + L"\\animations";

			CreateDirectoryW(animDir.c_str(), NULL);

			std::wstring animPath = animDir + L"\\";

			for (const char* c = AuExpKn5::PropSlots[p].object; *c != 0; c++)
			{
				animPath += (wchar_t)*c;
			}

			animPath += L".ksanim";

			//Sixteen frames over sixty degrees is under four degrees a step, and AC interpolates
			//between them. More would be wasted on a surface that only has two ends worth seeing.
			WriteKsAnim(animPath, AuExpKn5::PropSlots[p].object, px3, py3, pz3,
				nodeAt, geometry.propSwing[p], geometry.propRest[p], 16);
		}

		for (size_t k = 0; k < propParts[p].size(); k++)
		{
			AuExpKn5::MeshPart piece = model.parts[propParts[p][k]];

			const float pivot[3] = { propPivot[p][0], propPivot[p][1], propPivot[p][2] };
			RebaseIntoFrame(piece, pivot, px3, py3, pz3);

			char label[64];
			sprintf_s(label, "%s_MESH_%d", AuExpKn5::PropSlots[p].object, (int)k);
			piece.name = (propParts[p].size() == 1)
				? std::string(AuExpKn5::PropSlots[p].object) + "_MESH" : std::string(label);

			const AuExpKn5::Material& pieceMaterial = model.materials[piece.material];

			//The same shadow rules as the body's parts: a mostly cut-away mesh casts none,
			//and the back copy never does - see the note where those are written.
			const bool mostlyCutAway = pieceMaterial.maskTotalPixels > 0
				&& (float)pieceMaterial.maskCutPixels > 0.5f * (float)pieceMaterial.maskTotalPixels;

			WriteRealMesh(out, piece, useStamp[piece.material] != 0,
				pieceMaterial.cropU0, pieceMaterial.cropV0,
				pieceMaterial.cropU1, pieceMaterial.cropV1, !mostlyCutAway);

			if (wantsBack[propParts[p][k]])
			{
				const AuExpKn5::MeshPart back = FlipPart(piece);

				WriteRealMesh(out, back, useStamp[piece.material] != 0,
					pieceMaterial.cropU0, pieceMaterial.cropV0,
					pieceMaterial.cropU1, pieceMaterial.cropV1, false);
			}
		}
	}

	return WriteFile(fullFilename, out);
}

bool AuExpKn5::WriteCollider(const wchar_t* fullFilename, const Bounds& rawBounds,
	const Geometry& geometry, const Model& model, int& trianglesOut)
{
	trianglesOut = 0;

	Bounds bounds = Fallback(rawBounds);

	//This is the car's body shell, NOT the thin underside box that colliders.ini
	//describes. Every stock collider.kn5 spans the full height of the car - the E30's
	//runs 0.136 to 1.37 on a 1.37 m car - and starts at about its ground clearance.
	//
	//A first version wrote a 10 cm slab whose underside sat at 0.15 m while the car's
	//ride height was 0.2005 m, so the collision mesh was five centimetres BELOW the
	//floor and scraping the track while stationary. AC shoved the car up out of the
	//ground every frame, which no suspension or tyre setting could damp.
	//
	//The floor is the box's OWN minimum, not RIDE_HEIGHT. These bounds come from the
	//preview camera, which is measured from the road - the same fact the body's vertical
	//placement now rests on - so bounds.minY is already the car's floor height and needs
	//no correction at all.
	//
	//Overriding it with RIDE_HEIGHT was wrong because the two disagree badly: Automation
	//reports 0.2005 on the Bweb while the body really sits at 0.1004, which a ruler in
	//Automation put at 110-130 mm to the sideskirt. That left the collision shell a
	//full 10 cm above the paint it is supposed to stand in for.
	const float floor = (bounds.minY > 0.02f && bounds.minY < 0.5f)
		? bounds.minY
		: ((geometry.rideHeight > 0.02f && geometry.rideHeight < 0.5f)
			? geometry.rideHeight
			: bounds.minY + 0.12f);

	//Inset from the bodywork so the collision shell never sticks out past the paint
	const float halfWidth = (bounds.maxX - bounds.minX) * 0.5f * 0.92f;
	const float halfLength = (bounds.maxZ - bounds.minZ) * 0.5f * 0.95f;
	const float centreZ = (bounds.minZ + bounds.maxZ) * 0.5f;

	bounds.minX = -halfWidth;
	bounds.maxX = halfWidth;
	bounds.minZ = centreZ - halfLength;
	bounds.maxZ = centreZ + halfLength;
	bounds.minY = floor;

	if (bounds.maxY <= floor + 0.2f)
	{
		bounds.maxY = floor + 0.2f;
	}

	Buffer out;

	const char magic[6] = { 's', 'c', '6', '9', '6', '9' };

	for (int i = 0; i < 6; i++)
	{
		out.Byte((unsigned char)magic[i]);
	}

	out.Int(6);
	out.Int(0);

	//Never drawn, so the colour does not matter
	WriteMaterials(out, 128, 128, 128);

	WriteDummy(out, "FBX: collider.fbx", 1, 0.0f, 0.0f, 0.0f);
	WriteDummy(out, "collider", 1, 0.0f, 0.0f, 0.0f);

	//THE CAR'S OWN SHAPE WHEREVER THERE IS ONE, and the box only when there is not.
	//
	//The box is kept as the fallback rather than deleted: a car whose body mesh never arrived
	//still needs SOMETHING here, and the placeholder box is what the rest of the exporter
	//already falls back to for the same reason.
	std::vector<HullRing> rings;

	if (BuildHullRings(model, rings))
	{
		//INTO AC'S SPACE. The parts this hull is measured from are in the BODY's space, and
		//the car model does not shift them either - it carries the offset on its ROOT DUMMY
		//instead (see where bodyOffsetY is used below). collider.kn5's root is a plain zero
		//dummy, and the box this replaced came from m_CarBounds, which the preview camera
		//already measures FROM THE ROAD - so the box needed no correction and the hull does.
		//
		//Measured on the AVG MS5: the bodywork ends up at y 0.187..1.296 in AC while the first
		//hull was written at y -0.032..1.117. The whole shell sat 18.7 cm into the road, which
		//is exactly this offset and is why it looked nothing like the car.
		const float lift = geometry.groundKnown ? -geometry.groundY : 0.0f;

		for (size_t r = 0; r < rings.size(); r++)
		{
			for (int k = 0; k < HULL_RADIALS; k++)
			{
				rings[r].y[k] += lift;
			}

			rings[r].z += geometry.bodyShiftZ;
		}

		trianglesOut = WriteHullMesh(out, "collider", rings);
	}
	else
	{
		WriteBoxMesh(out, "collider", bounds);
		trianglesOut = 12;
	}

	return WriteFile(fullFilename, out);
}
