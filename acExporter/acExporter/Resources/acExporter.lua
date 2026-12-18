---------------------------------------------------
-- Assetto Corsa exporter for Automation
-- Steps 3-4: engine, drivetrain, brakes, electronics
---------------------------------------------------
--
-- Automation's Lua environment is restricted. Confirmed present: string.format,
-- string.sub, string.lower, string.gsub (including the text:gsub method form),
-- tostring, type, pairs and the # operator. Confirmed ABSENT: pcall. Anything else
-- is written out by hand below.
--
-- Because there is no pcall, an error anywhere takes the whole export down and the
-- user gets no files at all. So: every engine method goes through SafeCall, and no
-- table is indexed before Sub has checked it.


-- THE EXPORTER'S VERSION. The DLL replaces the token with Version.h's string as it hands
-- this script to Automation, so it is never edited here - see acExporter/Version.h.
local EXPORTER_VERSION = "@@EXPORTER_VERSION@@"

------------------------------------------------------------------------------------
-- Sandbox helpers
------------------------------------------------------------------------------------

-- Calls f protected if we can, straight if we cannot. Returns nil rather than raising.
--**SAFECALL DOES NOT CATCH ERRORS IN THE GAME.** Read the `pcall == nil` branch below: in
--Automation's sandbox there is no `pcall`, so SafeCall degrades to a bare call and ANY error
--inside `f` propagates and kills the whole export. What it protects against is `f` being nil,
--which is the common case it was written for, and that is all.
--
--The offline harness runs on lupa, which HAS pcall, so a call that throws is silently swallowed
--there and fatal in the game. **A probe that "costs nothing because SafeCall will catch it" is a
--probe that takes the user's export down** - that is not hypothetical, it happened on 2026-09-11
--calling a discovered method blind. Never call an engine method that has not been shown to work.
local function SafeCall(f, ...)
	if type(f) ~= "function" then
		return nil
	end

	if pcall == nil then
		return f(...)
	end

	local results = { pcall(f, ...) }

	if not results[1] then
		return nil
	end

	return results[2], results[3], results[4], results[5], results[6], results[7]
end


-- Nil-safe single step down a table path
local function Sub(parent, name)
	if type(parent) ~= "table" then
		return nil
	end

	return parent[name]
end


-- table.concat is not assumed to exist
local function JoinLines(list)
	local text = ""

	for i = 1, #list do
		text = text .. list[i] .. "\r\n"
	end

	return text
end


--math is not proven to exist in the sandbox
local PI = 3.1415926535897932


local function IsNumber(value)
	return type(value) == "number"
end


-- Returns fallback unless value is a usable number
--A CVT, as the closest thing AC can actually run.
--
--AC has no continuously variable transmission, and Automation reports one as its RATIO SPAN -
--two numbers, the lowest and highest ratio the belt can reach. Writing those two as gears is
--what the exporter did, and it produces a 2-speed box with an enormous hole in the middle: one
--car topped out around 100 km/h because second was all it had above walking pace.
--
--WHAT MODDERS DO instead is fill the span with a lot of closely spaced ratios and shift
--between them almost instantly, which from the driver's seat is indistinguishable from a belt
--sweeping through the range.
--
--FOURTEEN, raised from nine 2026-09-08 at the user's request, and the number is NOT VERIFIED.
--
--Nine was picked because it was PROVEN SAFE rather than because it was a limit: the largest
--gearbox in the local library is a nine-speed, so nine is a count AC certainly runs. The user
--believes the real cap is fourteen. That could not be confirmed from anywhere:
--
--    the installed fleet   113 cars, and the most any of them has is NINE - one car
--    Kunos' own SDK        drivetrain.ini is documented but no maximum is stated
--    ksGearRatioEditor     no gear-count strings in it
--    acs.exe               no GEAR_n strings at all; the keys are built at runtime
--
--So this is the user's number on trust, and the failure mode is loud rather than subtle: if AC
--caps lower, a CVT car will not load at all. **If that happens, put this back to 9** - nothing
--else needs changing, and only CVT cars read it.
--
--WHAT IT BUYS. The step between gears is the span's root, so more gears means a smaller rpm
--drop at every change - which is the whole point, since a real CVT never drops at all:
--
--    a 3.5x span      9 gears  16% per change      14 gears  10%
--    a 7x span        9 gears  22% per change      14 gears  16%
--
--GEOMETRICALLY SPACED, not evenly. A gearbox steps by a constant RATIO between gears, not a
--constant difference - that is what keeps the rpm drop the same at every change. Even spacing
--would crowd the tall gears together and leave a gap at the bottom, exactly where a CVT car
--needs its range.
local CVT_GEARS = 14

local function CvtRatios(span)
	if type(span) ~= "table" or #span < 2 then
		return nil
	end

	local low, high = span[1], span[#span]

	if not IsNumber(low) or not IsNumber(high) or low <= 0 or high <= 0 then
		return nil
	end

	--Automation lists the span low-ratio-first; make no assumption about which way round.
	if high > low then
		low, high = high, low
	end

	local out = {}
	local step = (high / low) ^ (1.0 / (CVT_GEARS - 1))
	local ratio = low

	for i = 1, CVT_GEARS do
		out[i] = ratio
		ratio = ratio * step
	end

	--The ends are the measured span and must land exactly on it rather than on whatever the
	--repeated multiplication accumulated to.
	out[1] = low
	out[CVT_GEARS] = high

	return out
end


--Automation's toe in degrees, as AC's TOE_OUT.
--
--NOT RADIANS, which is what this did and what the comment claimed. A car set to 1.5 degrees
--in Automation arrived in AC with 5.95 - four times over - and could not be driven past about
--30 km/h. Two things say the unit is a LATERAL OFFSET rather than an angle:
--
--  * the car above. 0.02618 was written, which is 1.5 degrees in radians, and Content Manager
--    reported 5.95 degrees. atan(0.02618 / 0.25) = 5.98, which is what it showed.
--  * the fleet. Across 134 axles the median TOE_OUT is 0.0002 and the largest 0.008. Read as
--    radians that median is 0.011 degrees, which is not a setting any car runs; read this way
--    it is 0.05 degrees, and the range becomes 0.05 to 1.8 - exactly where real toe lives.
--
--The 0.25 is measured from that first car rather than derived, so it is worth re-checking
--against the reported angle whenever a car with known toe is exported. What is certain is
--that radians was wrong by a factor of four.
--
--NOT CLAMPED. A car deliberately running a lot of toe should get what it asked for; the fault
--here was the conversion, not the value.
local TOE_REFERENCE = 0.1332

local function ToeOut(degrees)
	if not IsNumber(degrees) or degrees == 0 then
		return 0
	end

	--Automation gives toe-IN, AC wants toe-OUT, hence the sign.
	return -math.tan(degrees * PI / 180) * TOE_REFERENCE
end


local function NumberOr(value, fallback)
	if IsNumber(value) then
		return value
	end

	return fallback
end


------------------------------------------------------------------------------------
-- Exporter
------------------------------------------------------------------------------------

if CACExporter == nil then
	CACExporter = {}
	CACExporter.__index = CACExporter
end


------------------------------------------------------------------------------------
-- engine.ini + power.lut
------------------------------------------------------------------------------------

-- HOW MUCH OF THE ENGINE'S TORQUE REACHES THE ROAD.
--
-- AC MODELS NO DRIVETRAIN LOSS OF ITS OWN. There is no efficiency term anywhere in
-- drivetrain.ini - checked across every installed car - so whatever power.lut says arrives
-- at the tyres intact. The convention every Kunos car follows is that power.lut holds
-- torque AT THE WHEELS while ui_car.json quotes the CRANK figure; measured across the
-- naturally aspirated ones the UI number sits 8-22% above what the lut works out to.
--
-- The exporter was writing Automation's crank curve straight into power.lut, so the car
-- arrived with roughly a tenth more torque at the wheels than it should have had - it was
-- quicker in Assetto Corsa than Automation says it is. Content Manager spots the same
-- thing from the other end and calls it "suspiciously low transmission power loss".
--
-- Automation carries its own drivetrain model, so this is measured rather than assumed - and
-- it hands back the answer directly, as `DriveTrainLosses`. Despite the name that is an
-- EFFICIENCY, the fraction that survives: it reads 0.88 to 0.95 across the fleet, and a car
-- that lost 95% of its power down the propshaft would not move.
--
-- **THE EXPORTER USED TO IGNORE IT AND MULTIPLY TWO TERMS OUT OF THE BREAKDOWN INSTEAD.**
-- `gearboxEff * diffEff` is not the whole drivetrain - it leaves out the shafts - so every car
-- came out 1 to 2% too powerful, and `drivetrain.ini` printed Automation's real figure in a
-- comment while `power.lut` was built from the other one. Two files, one quantity, two numbers.
--
-- THE AWD CASE WAS THE WORST OF IT. The old code guessed that an all-wheel-drive car "pays the
-- differential twice" and squared `diffEff` to model the centre diff. Measured on the AVG
-- 180STR that guess gives 0.9321 where Automation says 0.8843 - the car arrived with 5.4% more
-- power at the wheels than it has. Automation's own figure already carries the centre diff, so
-- there is nothing left to apply and the doubling is gone.
--
-- The breakdown is still read, but only to say WHERE the loss went in the report.
function CACExporter.DrivetrainEfficiency(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")

	--The two ways Automation states the same number. The Results path is the one seen in every
	--dump; the call's first return is what the function is named for. Either is taken on trust
	--only after it looks like an efficiency, so an unexpected type just falls through.
	local losses, breakdown = SafeCall(CarCalculator.GetDrivetrainLosses, CarCalculator)
	local overall = NumberOr(Sub(Sub(TrimInfo, "Results"), "DriveTrainLosses"), 0)

	if overall <= 0.4 or overall > 1 then
		overall = NumberOr(losses, 0)
	end

	local gearbox = NumberOr(Sub(breakdown, "gearboxEff"), 0)
	local diff = NumberOr(Sub(breakdown, "diffEff"), 0)

	if overall > 0.4 and overall <= 1 then
		local note = string.format("%.4f, Automation's own figure for the whole drivetrain",
			overall)

		if gearbox > 0.4 and gearbox <= 1 and diff > 0.4 and diff <= 1 then
			note = note .. string.format(" (%.4f gearbox, %.4f diff, the rest in the shafts)",
				gearbox, diff)
		end

		return overall, note
	end

	--FALLBACK, if Automation gave no overall figure. The gearbox and the differential are the
	--two biggest losses, so their product is close, and the centre-diff doubling comes back
	--with it - it is a poor model of AWD but a better one than ignoring the centre diff.
	--Both have to look like efficiencies before either is trusted. A zero here would
	--silently delete the engine, which is a far worse failure than a slightly wrong guess
	if gearbox <= 0.4 or gearbox > 1 or diff <= 0.4 or diff > 1 then
		return 0.88, "0.88 assumed, Automation reported no usable drivetrain figures"
	end

	local efficiency = gearbox * diff
	local note = string.format("%.4f gearbox x %.4f diff, no overall figure given", gearbox, diff)

	local driveType = Sub(Sub(TrimInfo, "Gearbox"), "DriveType")
	local drivenWheels = Sub(driveType, "DrivenWheels")

	if drivenWheels == "ALL" or Sub(driveType, "CenterDiff") == "4X4" then
		efficiency = efficiency * diff
		note = note .. string.format(" x %.4f centre diff", diff)
	end

	return efficiency, note
end


-- Sea level, in Pascals. GetPressureMap reports ABSOLUTE pressure, so this is what has to
-- come off it before anything is a boost ratio.
local ATMOSPHERIC_PA = 101325


-- WHAT THE TURBO IS ACTUALLY DOING, PER RPM.
--
-- Automation's torque curve is already BOOSTED, and until now that was all AC ever saw: the
-- boost was baked flat into power.lut, so a turbo car had no lag, no spool and no boost
-- gauge. Bolting a [TURBO_0] section on without touching the curve would have roughly
-- doubled the power, because AC multiplies torque by (1 + boost).
--
-- `PeakBoost` alone cannot undo that - it is one number and boost varies with rpm. The map
-- can: GetPressureMap() hands back absolute pressure indexed [throttle][rpm]. Confirmed on a
-- real export: 101 throttle steps x 64 rpm steps, rising from 102401 Pa to a wastegate
-- plateau at 182385 Pa, which is a boost ratio of 0.80.
--
-- THE BINDING IS USERDATA, not a table, so Sub() returns nil on it and every access here
-- goes through pcall instead. That was measured, not guessed.
function CACExporter.BoostCurve(CarCalculator, rpmAxis)
	local function Peek(parent, name)
		if parent == nil then
			return nil
		end

		return SafeCall(function() return parent[name] end)
	end

	local engineCalc = Peek(CarCalculator, "EngineCalculator")
	local holder = Peek(engineCalc, "cpp") or engineCalc
	local getMap = Peek(holder, "GetPressureMap")

	if type(getMap) ~= "function" then
		return nil, "no GetPressureMap - engine left naturally aspirated"
	end

	local map = SafeCall(getMap, holder) or SafeCall(getMap)

	if type(map) ~= "table" then
		return nil, "GetPressureMap returned nothing usable"
	end

	--the LAST throttle row is full throttle, which is the only one AC's model has a use for
	local rows = 0

	for _ in pairs(map) do
		rows = rows + 1
	end

	local wide = map[rows]

	if type(wide) ~= "table" then
		return nil, "pressure map had no full-throttle row"
	end

	local cells = {}

	for i = 1, 4096 do
		if not IsNumber(wide[i]) then
			break
		end

		--negative would mean vacuum; an engine off boost simply makes none
		local ratio = (wide[i] - ATMOSPHERIC_PA) / ATMOSPHERIC_PA

		cells[#cells + 1] = ratio > 0 and ratio or 0
	end

	if #cells < 2 then
		return nil, "pressure map row was too short to read"
	end

	--RESAMPLED ONTO THE TORQUE CURVE'S OWN RPM POINTS. The two axes are not the same length
	--- measured 64 pressure columns against 63 torque points - and Automation does not say
	--what rpm each column stands for. Stretching one onto the other assumes only that both
	--span the same rev range.
	--
	--Being wrong about that costs almost nothing, and that is by construction rather than by
	--luck: the SAME boost figures are used to divide the curve here and to build the turbo
	--AC applies, so any error cancels in the product. What a misalignment could shift is
	--WHEN boost arrives, by about one step - not how much power the car makes.
	local out = {}
	local count = #rpmAxis

	for i = 1, count do
		local t = count > 1 and (i - 1) / (count - 1) or 0
		local at = 1 + t * (#cells - 1)
		local lo = math.floor(at)
		local hi = lo + 1

		if hi > #cells then
			out[i] = cells[#cells]
		else
			out[i] = cells[lo] + (cells[hi] - cells[lo]) * (at - lo)
		end
	end

	return out, string.format("%d throttle rows x %d rpm columns, resampled onto %d curve points",
		rows, #cells, count)
end


-- FITTING AC'S OWN TURBO MODEL TO THE MEASURED CURVE.
--
-- AC builds boost as `peak * (rpm / REFERENCE_RPM) ^ GAMMA`, held at the wastegate once it
-- gets there - so REFERENCE_RPM is where full boost arrives and GAMMA is the shape of the
-- spool below it. Both are read off the measured curve rather than invented.
--
-- WHY THIS CANNOT GET THE POWER WRONG. The curve is divided by the boost that THIS model
-- produces, not by the raw measurement, so whatever AC computes in game is exactly what was
-- divided out and the torque comes back as Automation stated it. A poor fit would change how
-- the spool FEELS; it cannot change what the engine makes. And above REFERENCE_RPM the model
-- is flat at the wastegate, where peak power lives, so that region is exact whatever GAMMA
-- turns out to be.
function CACExporter.FitTurbo(boost, rpmAxis)
	local peak = 0

	for i = 1, #boost do
		if boost[i] > peak then
			peak = boost[i]
		end
	end

	if peak < 0.01 then
		return nil
	end

	--FITTED AGAINST THE WHOLE CURVE, not read off two points of it.
	--
	--It used to take refRpm as the first sample within 1% of peak and gamma as a median of
	--log ratios. That works on a turbo, whose boost genuinely ramps, and FAILS COMPLETELY on
	--a positive-displacement supercharger, whose boost is nearly flat:
	--
	--  * a flat curve only touches its own peak at the very top, so "first within 1% of
	--    peak" returned the LAST rpm - 5800 on the first supercharged car exported
	--  * its true gamma fits below 1 (flatter than linear) and was then clamped up to 1
	--
	--So AC was told to ramp linearly to 5800 for a blower that really makes almost all its
	--boost off idle: no low-end shove, and boost still climbing at the top.
	--
	--AC has no supercharger of its own, so this is how the supercharged cars in the library
	--are written: GAMMA=1 with a LOW REFERENCE_RPM, the ramp finishing early and the
	--wastegate holding it flat from there. Two of them, by different authors, land on 1500
	--and 1200 independently. That is a shape this two-parameter model CAN express and the
	--old fit could not reach.
	--
	--Searching both parameters against every measured point finds that shape on its own,
	--without needing to know which kind of charger it is. A turbo still fits as a turbo.
	--
	--WHATEVER IT PICKS, THE POWER IS UNCHANGED: BuildPowerLut divides the curve by
	--TurboBoostAt using this same fit, so AC multiplies back exactly what was divided out.
	--A worse fit changes how the boost FEELS and what the gauge reads; it cannot change what
	--the engine makes.
	local top = rpmAxis[#rpmAxis]

	if not IsNumber(top) or top <= 0 then
		top = 8000
	end

	--TWO ANSWERS FROM ONE SEARCH: the one that is used, and the one the curve actually wants.
	--
	--GAMMA is held to 5 because that is the range 26 turbocharged cars in the library use.
	--That is a convention read off other people's cars, not a limit AC imposes, and it is
	--pinned at exactly 5.000 on six of nine turbo cars exported - which means the fit is being
	--stopped at the boundary rather than finding a best. A clamped gamma is a SOFTER knee, so
	--those cars make more low-end boost than Automation measured.
	--
	--Rather than raise it on a hunch, the unclamped best is searched for as well and reported
	--beside the used one. Nothing about the car changes; the next export just says what the
	--clamp is costing, in bar.
	local CLAMP = 5.0
	local WIDE = 20.0

	local best, bestError = nil, nil
	local free, freeError = nil, nil
	local counted = 0
	local candidate = 400

	while candidate <= top do
		local gamma = 1.0

		while gamma <= WIDE do
			local error = 0
			counted = 0

			for i = 1, #boost do
				local rpm = rpmAxis[i]

				if IsNumber(rpm) and rpm > 0 then
					local modelled = peak

					if rpm < candidate then
						modelled = peak * (rpm / candidate) ^ gamma
					end

					local off = modelled - boost[i]
					error = error + off * off
					counted = counted + 1
				end
			end

			if freeError == nil or error < freeError then
				free, freeError = { refRpm = candidate, gamma = gamma }, error
			end

			if gamma <= CLAMP and (bestError == nil or error < bestError) then
				best, bestError = { refRpm = candidate, gamma = gamma }, error
			end

			gamma = gamma + 0.25
		end

		candidate = candidate + 100
	end

	if best == nil then
		best = { refRpm = top, gamma = 2.5 }
		bestError = 0
	end

	if free == nil then
		free, freeError = best, bestError
	end

	--Reported as an RMS in BAR, which is a number that can be judged, rather than as a sum of
	--squares that cannot.
	local function rms(total)
		if counted < 1 or not IsNumber(total) or total < 0 then
			return 0
		end

		return math.sqrt(total / counted)
	end

	return {
		peak = peak,
		refRpm = best.refRpm,
		gamma = best.gamma,
		miss = rms(bestError),
		freeRefRpm = free.refRpm,
		freeGamma = free.gamma,
		freeMiss = rms(freeError),
		clamped = free.gamma > CLAMP
	}
end


-- What AC will compute for a given rpm, so the curve can be divided by exactly that.
function CACExporter.TurboBoostAt(fit, rpm)
	if fit == nil or not IsNumber(rpm) or rpm <= 0 then
		return 0
	end

	if rpm >= fit.refRpm then
		return fit.peak
	end

	--`^` rather than math.pow. Both work under Automation's LuaJIT, but math.pow was
	--removed in Lua 5.4 and the offline harness runs a newer Lua than the game does -
	--so the operator is what keeps this path testable. The older uses elsewhere in this
	--file are left alone; they are working code and not this change's business.
	return fit.peak * (rpm / fit.refRpm) ^ fit.gamma
end


-- AC reads the torque curve from a lookup table of "rpm|torque_Nm" lines and works out
-- power itself, which is the shape Automation stores internally - but see the note above
-- for whose torque it wants. The curve is scaled on the way out; ui_car.json is NOT, so
-- the two disagree by the drivetrain loss, which is what both AC and CM expect.
--
-- `fit` is the turbo, or nil. When there is one the curve is written UNBOOSTED, because AC
-- puts the boost back on top; see BoostCurve for why that division is safe.
function CACExporter.BuildPowerLut(curves, efficiency, fit)
	local rpm = Sub(curves, "RPM")
	local torque = Sub(curves, "Torque")

	if type(rpm) ~= "table" or type(torque) ~= "table" then
		return nil
	end

	local pointCount = #rpm

	if #torque < pointCount then
		pointCount = #torque
	end

	--0.88, THE SAME GUESS DrivetrainEfficiency MAKES, not 1. This is unreachable today -
	--both callers pass that function's return, which is already range-checked - but it
	--used to say `efficiency = 1`, and a silent 1 here is a car handed the full crank
	--curve at the wheels. That is the exact failure this whole path exists to prevent, so
	--the last line of defence should not be the one that reintroduces it.
	if not IsNumber(efficiency) or efficiency <= 0.4 or efficiency > 1 then
		efficiency = 0.88
	end

	local out = {}

	for i = 1, pointCount do
		if IsNumber(rpm[i]) and IsNumber(torque[i]) then
			--UNDO THE BOOST AUTOMATION ALREADY APPLIED. AC multiplies by (1 + boost) again
			--in game, so writing the boosted figure here would count it twice.
			local value = torque[i] * efficiency
			local boost = CACExporter.TurboBoostAt(fit, rpm[i])

			if boost > 0 then
				value = value / (1 + boost)
			end

			out[#out + 1] = string.format("%.0f|%.2f", rpm[i], value)
		end
	end

	if #out == 0 then
		return nil
	end

	return JoinLines(out)
end


-- AC's simple coast model is one reference point: the engine braking torque at a
-- given RPM, interpolated from zero. Automation carries the real friction curve, so
-- the reference point is read off it rather than guessed - but note that a straight
-- line from the origin understates friction low down, where the real curve is far
-- from linear. Worth revisiting if engine braking feels light.
function CACExporter.BuildCoastReference(curves, limiter)
	local rpm = Sub(curves, "RPM")
	local friction = Sub(curves, "TotalFriction")

	if type(rpm) ~= "table" or type(friction) ~= "table" then
		return nil, nil, "no friction curve"
	end

	--ONE SAMPLE OF THIS CURVE IS NOT ENOUGH TO TRUST.
	--
	--AC's coast model is a straight line from the origin through a single reference point,
	--so the only quantity that survives into the physics is the SLOPE - torque over the rpm
	--it was read at. This used to read TotalFriction at the HIGHEST rpm sampled, and that
	--is the one sample worth trusting least. Measured across the twenty cars exported so
	--far, against the 108 other installed cars with readable data:
	--
	--    installed  p10  7.14   median 12.35   p90 18.95   Nm per 1000 rpm
	--    ours       p10  1.42   median  4.72   p90 19.80
	--
	--THOSE 108 ARE THIRD-PARTY CARS, NOT KUNOS ONES. Kunos ship their data packed inside
	--data.acd and only four ks_ cars are unpacked, so no comment in this file that cites a
	--"stock" ini figure is quoting a factory value - they are all quoting what other authors
	--shipped. That is still the right bar for a number nobody hand-checks, but it is a fleet
	--convention rather than a standard, and it is worth knowing which one is being met.
	--
	--Our median sat below that fleet's FIFTH percentile. That is not a few bad cars needing a
	--guard, it is over half the fleet, and it is why revs hang between shifts and why an
	--idling car spools up to the limiter on its own.
	--
	--The tail is where it goes wrong. Both cars that came back NEGATIVE (-59.6 Nm and -45.5
	--Nm) hit it at exactly their top sample, and the rest of the too-low readings cluster at
	--the high-rpm end too - 28.6 Nm of friction on a 535 Nm engine, 19.4 Nm on another. Those
	--are not plausible motoring torques, so the last sample is not simply the curve's honest
	--value at the limiter.
	--
	--So the whole curve is used instead of one end of it: take the slope AT EVERY SAMPLE and
	--keep the MEDIAN. One bad sample, or a handful, cannot move a median, and it needs no
	--opinion about which end is the suspect one. It also lands naturally in the middle of the
	--rev range - which is where the coast line most wants to be right, since a line through
	--the origin can only be correct at one rpm and the mid-range is where a car drives.
	local slopes = {}

	for i = 1, #rpm do
		if IsNumber(rpm[i]) and IsNumber(friction[i]) and rpm[i] > 0 then
			slopes[#slopes + 1] = friction[i] / rpm[i]
		end
	end

	if #slopes == 0 then
		return nil, nil, "no usable friction samples"
	end

	table.sort(slopes)

	local slope

	if #slopes % 2 == 1 then
		slope = slopes[(#slopes + 1) / 2]
	else
		slope = (slopes[#slopes / 2] + slopes[#slopes / 2 + 1]) * 0.5
	end

	--The reference rpm itself is free - any point on the line describes the same line - so
	--it is written at the limiter, which is what half the stock fleet does and makes the
	--file read the way a hand-authored one does.
	local refRPM = NumberOr(limiter, nil)

	if not IsNumber(refRPM) or refRPM <= 0 then
		refRPM = rpm[#rpm]
	end

	if not IsNumber(refRPM) or refRPM <= 0 then
		return nil, nil, "no reference rpm"
	end

	--AND A GUARD, FOR CURVES THAT ARE NOT FRICTION AT ALL.
	--
	--A negative coast torque does not slow the engine, it DRIVES it, which is how a parked
	--car revved itself to destruction. This is the outlier catcher and NOT the mechanism -
	--if the median above is doing its job most cars never reach it. The bounds are the
	--installed fleet's p10 and p90, and the export report names every car that hits one, so a fleet
	--quietly living on the clamp cannot go unnoticed the way the last-sample read did.
	local MIN_SLOPE = 7.14 / 1000
	local MAX_SLOPE = 18.95 / 1000
	local note = nil

	if slope < MIN_SLOPE then
		note = string.format("raised from %.1f", slope * 1000)
		slope = MIN_SLOPE
	elseif slope > MAX_SLOPE then
		note = string.format("lowered from %.1f", slope * 1000)
		slope = MAX_SLOPE
	end

	return refRPM, slope * refRPM, note
end


-- Rotational inertia of everything turning with the crank, in kg*m^2.
--
-- Automation gives the real flywheel and crank masses in the engine weight breakdown,
-- so only the radii are assumed: the flywheel as a disc at 0.11 m, the crank as a disc
-- at its throw. The flywheel dominates - an earlier version guessed the whole assembly
-- at the crank throw and came out five times too low.
--
-- Sanity range: AC road cars sit around 0.08-0.15, light race engines around 0.05-0.09.
function CACExporter.EngineInertia(results)
	local baseValues = Sub(Sub(results, "WeightBreakdown"), "BaseValues")

	local flywheelMass = Sub(baseValues, "Flywheel")
	local crankMass = Sub(baseValues, "Crank")

	if not IsNumber(flywheelMass) then
		-- No breakdown: fall back on a fraction of total engine mass
		flywheelMass = NumberOr(Sub(results, "Weight"), 60) * 0.12
	end

	crankMass = NumberOr(crankMass, 0)

	local flywheelRadius = 0.11
	local crankRadius = 0.04

	local inertia = 0.5 * flywheelMass * flywheelRadius * flywheelRadius
					+ 0.5 * crankMass * crankRadius * crankRadius

	if inertia < 0.02 then
		inertia = 0.02
	end

	if inertia > 0.35 then
		inertia = 0.35
	end

	return inertia
end


------------------------------------------------------------------------------------
-- engine-sim: the engine as a .mr script
------------------------------------------------------------------------------------

-- WHY THIS FILE IS WRITTEN AT ALL.
--
-- Automation's own engine audio may only be used in Automation and BeamNG, so the sound has
-- to be generated rather than borrowed. AngeTheGreat's Engine Simulator (MIT) synthesises an
-- engine note from physics, and everything it needs is something Automation already reports -
-- bore, stroke, compression, cylinder count, the cam, the exhaust. So the exporter writes the
-- engine out in its script format and the note gets made from the real numbers.
--
-- PROVEN BY EAR FIRST. A hand-written version of this file for the 180T was judged "about the
-- right engine" before a line of this was written, and the two things that sounded wrong -
-- muffling and compression - were both values that had been guessed rather than read. That is
-- the entire argument for generating it: the model was already right, the inputs were thin.
--
-- The output is NOT the sound. It is the input to engine-sim, which is run separately to
-- record the samples; see the acTweaker sound job for what happens to them afterwards.


-- Firing order by cylinder count, as the ORDER CYLINDERS FIRE IN, one-based.
--
-- engine-sim wants each rod journal's angle across the 720 degree cycle, and those angles ARE
-- the firing order: cylinder n fires at (position of n in this list) * 720 / cylinders. Taken
-- modulo 360 they come back out as the crank the engine really has - for an inline four,
-- 0/180/180/0, which is a flat plane crank.
--
-- These are the conventional orders. A V engine's is not simply its inline equivalent, so the
-- vee entries are listed separately rather than derived, and anything not named here falls
-- back to firing in cylinder order - even, wrong for the character, but never silent: the
-- report says when the fallback was used.
local FIRING_ORDERS = {
	--INLINE, and these are the conventional orders.
	I2 = { 1, 2 },
	I3 = { 1, 2, 3 },
	I4 = { 1, 3, 4, 2 },
	I5 = { 1, 2, 4, 5, 3 },
	I6 = { 1, 5, 3, 6, 2, 4 },

	--MULTI-BANK, and these are READ OFF engine-sim's own engines rather than looked up,
	--because those are known to run and a firing order that disagrees with the geometry
	--produces an engine that does not. V6 is the odd-fire and even-fire pair, V8 the GM LS,
	--V10 the LFA, B4 the Subaru EJ25.
	V6 = { 1, 6, 5, 4, 3, 2 },
	V8 = { 1, 8, 7, 2, 6, 5, 4, 3 },
	V10 = { 1, 2, 3, 4, 7, 8, 9, 10, 5, 6 },
	B4 = { 1, 3, 2, 4 },

	--NO STOCK REFERENCE for these two. The V12 in the assets is a Merlin, which fires
	--twelve cylinders off six wires - a wasted-spark arrangement that is not what a modern
	--V12 does - and there is no flat six at all. These are the conventional orders, and the
	--dyno check matters more than usual on them.
	V12 = { 1, 12, 5, 8, 3, 10, 6, 7, 2, 11, 4, 9 },
	B6 = { 1, 6, 2, 4, 3, 5 }
}


-- WHAT SHAPE THE ENGINE IS, from the BANK COUNT rather than from guessing at a name.
--
-- This used to match the literal string "_V_" in Automation's block-type key, and a real car
-- came through as `EngBlock_V90_Name` - a 90 degree V8 - which does not contain it. It fell
-- through to inline, then could not find an inline-8 firing order, and generated a straight
-- eight firing in cylinder order. Every part of that was wrong, and the correct answer was
-- sitting unused in the same table: BlockConfig.CylinderBanks said 2.
--
-- So the bank count decides, and the name is consulted only for the angle it carries. Names
-- seen so far are EngBlock_Inl_Name and EngBlock_V90_Name, and the pattern below reads the
-- number out of anything shaped like V60, V90, V120 without needing to know the whole set.
local function EngineLayout(platformInfo, cylinders)
	local name = tostring(Sub(Sub(platformInfo, "BlockType"), "Name"))
	local banks = NumberOr(Sub(Sub(platformInfo, "BlockConfig"), "CylinderBanks"), 1)

	if string.find(name, "Boxer", 1, true) ~= nil or string.find(name, "Flat", 1, true) ~= nil then
		return "B", 180.0, 2
	end

	if banks >= 2 then
		--The angle as the name states it, which beats any convention. Only if the name
		--carries none does this fall back: 60 degrees for a six, 90 for everything else,
		--which is what the overwhelming majority of production vee engines use.
		local stated = string.match(name, "V(%d+)")
		local angle = NumberOr(tonumber(stated or ""), nil)

		if not IsNumber(angle) or angle <= 0 or angle > 180 then
			angle = (cylinders == 6) and 60.0 or 90.0
		end

		return "V", angle, 2
	end

	return "I", 0.0, 1
end


-- HOW MUCH SILENCING THE CAR ACTUALLY HAS, across BOTH muffler stages and the air filter.
--
-- The impulse response IS the exhaust - it is the ring the pipework gives back - so picking
-- the wrong one is audible. But the response alone cannot express everything, because the
-- ladder RUNS OUT: a car with two reverse-flow silencers and one with a single reverse-flow
-- both land on mild_exhaust_0_reverb, the most muffled response that exists, and sound
-- identically loud. That is why a road engine came back sounding like a race car - it was
-- being given one silencer when it had two, and no air filter at all.
--
-- So the stages are SUMMED rather than maxed, and the total drives three things: which rung
-- of the ladder, how big the silencer volume is, and how restrictive the outlet is. Volume
-- and restriction keep working after the ladder has topped out.
--
-- AND IT IS READ OFF AUTOMATION'S OWN NUMBER, not off the muffler's name. Every muffler carries
-- `BestNoiseloss`, which is the share of the noise that SURVIVES it - 1.00 straight through,
-- down to 0.60 for the quietest - and across the 27 exported cars the four types Automation
-- ships measure:
--
--     Muffler_None       noiseloss 1.00   backpressure 0.90
--     Muffler_Straight   noiseloss 0.75   backpressure 1.00
--     Muffler_Confused   noiseloss 0.65   backpressure 1.20
--     Muffler_Reverse    noiseloss 0.60   backpressure 1.30
--
-- The name rule scored the first, second and fourth of those correctly and gave the third
-- ZERO, because "Muffler_Confused_Name" is Automation's internal name for the absorption
-- silencer and contains none of the words it looked for. Six mufflers across five exported
-- cars are that type, and the worst of them is the Mars LXS, which has TWO of them: it was
-- being written as a car with a completely open exhaust - the loudest rung of the ladder, the
-- smallest silencer, no restriction - when it has as much silencing as anything in the fleet.
--
-- The name is kept as the fallback, for a muffler that arrives without the number.
function MufflingScore(muffler)
	local loss = Sub(muffler, "BestNoiseloss")

	if IsNumber(loss) and loss > 0.0 and loss <= 1.0 then
		--The thresholds sit between the four measured values, so each known type lands on the
		--rung the name rule gave it and anything new is placed by how quiet it actually is.
		if loss >= 0.95 then
			return 0
		end

		if loss >= 0.70 then
			return 1
		end

		if loss >= 0.62 then
			return 2
		end

		return 3
	end

	local name = tostring(Sub(muffler, "Name"))

	if string.find(name, "Reverse", 1, true) ~= nil then
		return 3
	end

	if string.find(name, "Absorption", 1, true) ~= nil
		or string.find(name, "Baffled", 1, true) ~= nil
		or string.find(name, "Confused", 1, true) ~= nil then
		return 2
	end

	if string.find(name, "Straight", 1, true) ~= nil
		or string.find(name, "Glasspack", 1, true) ~= nil then
		return 1
	end

	return 0
end


function ExhaustImpulse(modelInfo)
	local first = MufflingScore(Sub(modelInfo, "Muffler1"))
	local second = MufflingScore(Sub(modelInfo, "Muffler2"))
	local total = first + second

	--Bypass valves open the exhaust up when they open, so a car that has them is louder than
	--its silencers suggest.
	if string.find(tostring(Sub(Sub(modelInfo, "ExhaustBypassValves"), "Name")),
		"None", 1, true) == nil then
		total = total - 1
	end

	if total < 0 then
		total = 0
	end

	local impulse = "minimal_muffling_01"

	if total >= 4 then
		impulse = "mild_exhaust_0_reverb"
	elseif total == 3 then
		impulse = "mild_exhaust_0"
	elseif total == 2 then
		impulse = "minimal_muffling_03"
	elseif total == 1 then
		impulse = "minimal_muffling_02"
	end

	return impulse, total, string.format("%d + %d stages", first, second)
end


-- WHAT THE AIR FILTER DOES TO THE INTAKE, which until now was nothing at all.
--
-- A filter is a silencer as much as the muffler is, and every car has one. Automation names
-- it - FuelSys_InjFilter_StandardMid_Name, FuelSys_InjFilter_PerfMidRange_Name - and the
-- middle word is the part that matters. Returns a restriction from 0 (none, a race intake)
-- to 3 (a quiet road filter), which scales the intake flow below.
--HOW MUCH THE SPRING STIFFENS AS IT COMPRESSES, as a fraction of its own rate.
--
--**AUTOMATION'S SPRING CHOICE REACHES THE EXPORT IN NO OTHER WAY.** Measured 2026-09-11 by
--exporting one car twice, changing only the spring type: `suspensions.ini` came out BYTE
--IDENTICAL. `SpringStiffness` is a separate slider - 20000 front, 18000 rear on both - and the
--type moves only Automation's own scoring (`comfort` 1 -> 1.02, `sport` 1 -> 0.97) and one
--physical figure, `CachedSuspension.CaseA.ExtraLoadCap`, which went **357.2 -> 595.3**.
--
--That last number is the whole justification for this. Extra load capacity with an unchanged
--spring rate is precisely what a progressive spring buys: it stiffens under compression, so the
--car carries more before it runs out of travel. Automation models the consequence and we were
--throwing it away.
--
--WHY A FRACTION OF THE RATE RATHER THAN A FIXED FIGURE. `PROGRESSIVE_SPRING_RATE` is in N/m per
--m of travel, so it has to scale with the car - 10000 on a 9000 N/m kit car is a different
--suspension from 10000 on a 236000 N/m formula car. Of the 57 non-zero sections in the library
--the ratio to `SPRING_RATE` runs 0.001 to 24 with a **median of 0.091**, so there is no
--convention to copy, only a centre of mass. 0.10 is that centre, rounded.
--
--DERIVING IT FROM ExtraLoadCap WAS TRIED AND DROPPED. Treating the extra capacity as the integral
--of the progressive term over the travel gives 96,000-146,000 N/m/m depending on which travel
--figure is used - six to ten times anything in the library. A derivation that lands that far
--outside every real car is measuring something other than what it thinks, so it is not used.
--
--ACTIVE SPRINGS GET NOTHING, deliberately. AC has no active suspension - zero hits for any such
--key across 918 installed cars - and a progressive term is not what an actively controlled
--spring does. Silence is more honest than a wrong shape. Same for anything unrecognised: the
--fallback is the linear spring the exporter has always written.
local SPRING_PROGRESSION_RATIO = 0.10

--The names are localisation keys of the form `Springs_<type>_Name`, matched the same way the
--intake and differential names are. Only Progressive has been SEEN in a dump; the gas springs
--are listed from Automation's own UI and their exact keys are a guess - a guess that costs
--nothing, because a name that does not match falls through to a linear spring, which is what
--the exporter wrote before this existed.
local PROGRESSIVE_SPRINGS = {
	"Springs_Progressive",
	"Springs_Hydropneumatic",
	"Springs_Air",
}


function SpringProgression(TrimInfo, wheelRate)
	local name = tostring(Sub(Sub(TrimInfo, "Springs"), "Name"))

	if not IsNumber(wheelRate) or wheelRate <= 0 then
		return 0
	end

	for i = 1, #PROGRESSIVE_SPRINGS do
		if string.find(name, PROGRESSIVE_SPRINGS[i], 1, true) ~= nil then
			return wheelRate * SPRING_PROGRESSION_RATIO
		end
	end

	return 0
end


--CARBURETTOR OR INJECTION, AND WHAT IT MEANS TO THE INTAKE.
--
--**ENGINE SIMULATOR HAS NO SWITCH FOR THIS.** Its intake is a plenum, runners and a throttle, and
--`k_carb()` is only its CFM-to-coefficient unit conversion - used for every intake in its part
--library whatever feeds it. Both intakes that library ships are carburetted big blocks. So there
--is no "carburettor mode" to turn on; what actually differs is the MANIFOLD GEOMETRY, and that is
--what gets set here.
--
--A carburettor sits close to the ports on a short manifold. A plenum injection system runs long
--runners from a shared box. Runner length sets the intake's resonant frequency directly, so 8
--inches against 6 is a third of an octave of induction tone - which is the part of the difference
--a listener actually hears.
--
--AUTOMATION STATES IT THREE WAYS and we were reading NONE of them: `FuelSystemType.Name`
--(`FuelSys_Inj_Name`), its `.Tutorial` ("Fuel Injection") and `IntakeManifold.Name`
--(`FuelSys_InjIntake_PerCyl_Name`). `IntakeRestriction` below parses the intake name already, but
--only for Race/Perf/Eco/Standard, discarding the Inj/Carb word sitting in the same string.
--
--MATCHED ON "Carb", THE SAME WAY EVERY OTHER PART NAME HERE IS. Only the injection keys have been
--seen in a dump, so the carburettor spelling is inferred from Automation's own convention -
--`FuelSys_<type>_Name`. A wrong guess costs nothing: an unmatched name gives the injection
--geometry, which is what every car got before this existed.
local CARB_RUNNER_INCHES = 6.0
local INJECTION_RUNNER_INCHES = 8.0

--AND HOW BIG THE BOX BEHIND THE THROTTLE IS, which is the other half of induction character.
--
--The plenum is the shared chamber every cylinder draws from. Each intake stroke is a sharp pull,
--and the plenum BUFFERS those pulses before they reach the throttle - a big one smooths them into
--a hiss, a small one lets each punch through as the rasp you hear from Webers on trumpets. Runner
--length sets the PITCH of that resonance; plenum volume sets how much of it survives to be heard.
--
--THE EXPORTER GAVE EVERY ENGINE A PLENUM THE SIZE OF ITS OWN DISPLACEMENT. For a plenum-injected
--car that is about right - a modern four with a two litre airbox is an ordinary thing. For a
--carburettor it is nonsense: the chamber under a carb is a casting a few inches deep, not a box
--the size of the engine.
--
--0.27 IS ENGINE SIMULATOR'S OWN NUMBER, not a guess. Its part library ships
--`chevy_bbc_stock_intake` with a 2.0 litre plenum, and a big block Chevy is 454 cubic inches -
--7.44 litres. 2.0/7.44 = 0.269. Its default in `objects.mr` is the same 2.0 litres, and that
--library intake is CARBURETTED, which is exactly the case being set here.
--
--ONLY THE CARBURETTED CASE MOVES. The injected rule stays at 1:1 because nothing here measures it
--and it is what every existing car already sounds like; changing both would be a blanket
--recalibration of the whole fleet's induction on the strength of one reference.
local PLENUM_LITRES_PER_LITRE_CARB = 0.27

--A FLOOR, because a small engine scaled by 0.27 lands under half a litre while engine-sim's own
--default is 2.0. Nothing has been measured down there, and a chamber that small is as likely to
--ring oddly as to sound characterful.
local PLENUM_MINIMUM_LITRES = 0.5

--AND HOW WIDE THE PLENUM IS WHERE THE AIR GOES IN, per litre of engine. Engine simulator's own
--two intakes both say 100 cm2 on a 7.44 L big block.
local PLENUM_AREA_CM2_PER_LITRE = 13.4

--AND HOW MANY THROTTLES THERE ARE, which is the other half of what the manifold IS.
--
--Automation names it - `FuelSys_CarbIntake_Single_Name`, `_Twin_`, `_Octa_`,
--`FuelSys_InjIntake_Single_Name`, `_PerCyl_` - and the exporter read none of it. Across the 27
--exported cars that is not a rare corner: 8 of the 22 injected cars run INDIVIDUAL THROTTLE
--BODIES and one of the five carburetted ones runs eight carburettors. All of them were written
--as a single throttle on a shared plenum, which is the one thing they are not.
--
--It matters because the plenum is what stands between the intake pulses and the outside. One
--throttle on a shared box smooths six or eight pulls into a hiss; a throttle per cylinder has
--almost nothing in between, and each intake stroke arrives as its own bark. That is the
--difference between a saloon and a car on trumpets, and it is most of induction character.
--HOW MANY THROTTLES, AS A COUNT, because the word is not the answer on its own. Automation's
--`Octa` is EIGHT carburettors: on a V8 that is one per cylinder and on the tester's V16 it is one
--per pair, which is a different manifold. `PerCyl` is injection's name for one each, whatever the
--engine has. Returns the count, or 0 meaning "one per cylinder, however many that is".
function IntakeManifoldThrottles(modelInfo)
	local name = tostring(Sub(Sub(modelInfo, "IntakeManifold"), "Name"))

	if string.find(name, "PerCyl", 1, true) ~= nil then
		return 0, "PerCyl"
	end

	for word, count in pairs({ Octa = 8, Hexa = 6, Quad = 4, Twin = 2, Dual = 2, Single = 1 }) do
		if string.find(name, word, 1, true) ~= nil then
			return count, word
		end
	end

	return 1, "Single"
end


--AND WHERE THAT SITS BETWEEN THE TWO ENDS: 0 is one throttle feeding the whole engine, 1 is one
--each. Everything about the manifold - how much plenum there is, how long the runners are, how
--open the way in is - runs between those, because that is what the geometry actually does.
function ThrottleShare(count, cylinders)
	if cylinders < 2 then
		return 1.0
	end

	local per = (count <= 0) and 1.0 or (count / cylinders)

	if per > 1.0 then
		per = 1.0
	end

	--Measured from one throttle, not from zero: a single throttle on a four is `per` 0.25 and
	--must come out at 0, the same as a single on a sixteen.
	local one = 1.0 / cylinders

	return (per - one) / (1.0 - one)
end


function FuelSystemIsCarburetted(modelInfo)
	--Both fields, because either is enough to say and a car might carry one and not the other.
	for _, path in ipairs({ "FuelSystemType", "IntakeManifold" }) do
		local name = tostring(Sub(Sub(modelInfo, path), "Name"))

		if string.find(name, "Carb", 1, true) ~= nil then
			return true
		end
	end

	return false
end


local function IntakeRestriction(modelInfo)
	local name = tostring(Sub(Sub(modelInfo, "Intake"), "Name"))

	if string.find(name, "Race", 1, true) ~= nil
		or string.find(name, "None", 1, true) ~= nil then
		return 0, "race"
	end

	if string.find(name, "Perf", 1, true) ~= nil
		or string.find(name, "Sport", 1, true) ~= nil then
		return 1, "performance"
	end

	if string.find(name, "Eco", 1, true) ~= nil
		or string.find(name, "Long", 1, true) ~= nil then
		return 3, "economy"
	end

	return 2, "standard"
end


function CACExporter.BuildEngineSimFile(CarCalculator)
	local CarInfo = Sub(CarCalculator, "CarInfo")
	local TrimInfo = Sub(CarInfo, "TrimInfo")
	local EngineInfo = Sub(TrimInfo, "EngineInfo")
	local PlatformInfo = Sub(EngineInfo, "PlatformInfo")
	local ModelInfo = Sub(EngineInfo, "ModelInfo")
	local Results = Sub(ModelInfo, "Results")

	if type(ModelInfo) ~= "table" or type(PlatformInfo) ~= "table" then
		return nil, "no engine tables"
	end

	local cylinders = NumberOr(Sub(Sub(PlatformInfo, "BlockConfig"), "Cylinders"), 0)

	--THE VARIANT'S BORE AND STROKE, NOT THE FAMILY'S.
	--
	--Automation designs an engine FAMILY - a block - and then variants within it, and a
	--variant may be bored or stroked differently from the family it belongs to. ModelInfo
	--carries the variant, PlatformInfo the family, and this used to read the family:
	--
	--    family   111.1 x 95.3  ->  7.39 litres
	--    variant  105.5 x 81.8  ->  5.72 litres   and Automation's Capacity says 5.72
	--
	--Thirty percent too big, which made the generated V8 produce 836 Nm against the 398 the
	--car actually makes. It was invisible on the first two cars tested because their family
	--and variant values happen to be identical - so the failure only appeared once a car
	--used the family system as intended.
	--
	--PlatformInfo remains the fallback: a variant that does not override should still work.
	local bore = NumberOr(Sub(ModelInfo, "Bore"), NumberOr(Sub(PlatformInfo, "Bore"), 0))
	local stroke = NumberOr(Sub(ModelInfo, "Stroke"), NumberOr(Sub(PlatformInfo, "Stroke"), 0))

	if cylinders < 1 or cylinders > 16 or bore <= 0 or stroke <= 0 then
		return nil, "bore, stroke or cylinder count unreadable"
	end

	--Every one of these is READ, not assumed. The comment in the hand-written version of this
	--file listed them as guesses; they are not guesses any more.
	local compression = NumberOr(Sub(ModelInfo, "Compression"), 9.5)
	local limiter = NumberOr(Sub(ModelInfo, "RPMLimit"), NumberOr(Sub(Results, "MaxRPM"), 7000))
	local idle = NumberOr(Sub(Results, "IdleSpeed"), 800)
	local camProfile = NumberOr(Sub(ModelInfo, "CamProfileSetting"), 0.5)
	local intakeValves = NumberOr(Sub(Sub(PlatformInfo, "Valves"), "IntakeValves"), 2)
	local exhaustValves = NumberOr(Sub(Sub(PlatformInfo, "Valves"), "ExhaustValves"), 2)
	local exhaustDia = NumberOr(Sub(ModelInfo, "ExhaustDiameter"), 2.5)
	local intakeSize = NumberOr(Sub(ModelInfo, "IntakeSize"), 0.5)

	--WHAT FEEDS IT, read here rather than at the intake block, because the engine's own jitter
	--is decided before that block is written - see FuelSystemIsCarburetted and
	--IntakeManifoldThrottles for what each of these means.
	local carburetted = FuelSystemIsCarburetted(ModelInfo)
	local throttleCount, throttleWord = IntakeManifoldThrottles(ModelInfo)
	local headerLength = NumberOr(Sub(Sub(ModelInfo, "Headers"), "Length"), 0.5)
	local exhaustNoise = NumberOr(Sub(Results, "ExhaustNoise"), 30.0)
	local intakeNoise = NumberOr(Sub(Results, "IntakeNoise"), 18.0)
	local flywheel = NumberOr(Sub(Sub(Sub(Results, "WeightBreakdown"), "BaseValues"),
		"Flywheel"), 0)

	--GEOMETRY. Bore and stroke are millimetres, so the swept volume per cylinder is in cc and
	--the chamber follows from the compression ratio: CR = (Vd + Vc) / Vc.
	local displacement = (PI / 4.0) * (bore / 10.0) * (bore / 10.0) * (stroke / 10.0)

	--AND CHECKED AGAINST WHAT AUTOMATION SAYS, because geometry this basic being wrong is
	--invisible everywhere else - the engine still runs, it is simply the wrong size, and the
	--only symptom is torque that is out by the same proportion. Reading the family bore
	--rather than the variant put a V8 thirty percent oversize and nothing complained.
	local capacityNote = ""
	local stated = NumberOr(Sub(Sub(TrimInfo, "Results"), "Capacity"), 0)

	if stated > 0.01 then
		local ours = displacement * cylinders / 1000.0
		local ratio = ours / stated

		if ratio < 0.97 or ratio > 1.03 then
			capacityNote = string.format(
				" -- WARNING: geometry gives %.2f L but Automation says %.2f L (%.0f%%)",
				ours, stated, ratio * 100.0)
		end
	end
	local chamber = displacement / (compression - 1.0)

	if compression <= 1.05 then
		chamber = displacement / 8.5
	end

	--Rod length and piston compression height are the two Automation genuinely does not
	--report. A 1.65 rod ratio is ordinary across everything from a small four to a V8, and
	--the deck height then follows from the three of them, so only ONE number is invented
	--rather than two.
	local rodLength = stroke * 1.65
	local compHeight = bore * 0.36
	local deck = (stroke / 2.0) + rodLength + compHeight

	local layout, bankAngle, banks = EngineLayout(PlatformInfo, cylinders)

	if cylinders < banks then
		banks = 1
	end

	local order = FIRING_ORDERS[layout .. tostring(cylinders)]
	local orderNote = layout .. tostring(cylinders)

	if order == nil or #order ~= cylinders then
		order = {}

		for i = 1, cylinders do
			order[i] = i
		end

		orderNote = orderNote .. " (unknown, firing in cylinder order)"
	end

	--WHEN EACH CYLINDER FIRES, spread evenly across the 720 degree cycle in firing order.
	--This is also where its cam lobes go, and when its ignition wire is connected.
	local fireAt = {}

	for slot = 1, cylinders do
		fireAt[order[slot]] = (slot - 1) * (720.0 / cylinders)
	end

	--WHICH BANK EACH CYLINDER SITS ON. Odd numbers on the first, even on the second, which
	--is what every multi-bank engine in engine-sim's assets does - the LS, both V6s, the LFA
	--and the Subaru boxer all number them that way.
	local bankOf = {}

	for i = 1, cylinders do
		bankOf[i] = (banks == 1) and 1 or (2 - (i % 2))
	end

	--AND THE CRANK ANGLE EACH ONE HANGS OFF.
	--
	--    journal = (firing time + bank offset) mod 360
	--
	--Derived by hand and WRONG twice before this; it is now checked against three stock
	--engines and reproduces all three exactly, including the 60 degree V6's split crankpins
	--(60, 300, 180) and the LS's shared ones (four angles serving eight cylinders). The bank
	--offset is the full vee angle, since the banks sit at plus and minus half of it.
	--
	--For an inline the offset is zero, so this collapses to the firing time and the inline
	--behaviour that is already proven is unchanged.
	local angleOf = {}

	for i = 1, cylinders do
		if banks == 1 then
			--INLINE IS LEFT EXACTLY AS IT WAS. A crank angle is periodic in 360, so reducing
			--it changes nothing physically - but the inline path is proven working and the
			--stock straight sixes write the un-reduced form (0, 480, 240, 600, 120, 360), so
			--there is no reason to alter a byte of what already sounds right for the sake of
			--tidiness. Only the multi-bank case needs the wrap.
			angleOf[i] = fireAt[i]
		else
			local offset = (bankOf[i] == 2) and bankAngle or 0.0
			angleOf[i] = math.fmod(fireAt[i] + offset, 360.0)

			if angleOf[i] < 0 then
				angleOf[i] = angleOf[i] + 360.0
			end
		end
	end

	--WHICH CYLINDERS SHARE A CRANKPIN, and the answer differs by configuration rather than
	--being a tidy-up. On a vee two connecting rods sit on ONE pin, which is why a V8 has four
	--journals; on a boxer the opposed cylinders have their own pins, which is precisely what
	--makes it a boxer rather than a 180 degree V. Both are visible in the stock engines: the
	--LS declares four journals for eight cylinders, the EJ25 four for four.
	local journalOf, journalAngles = {}, {}

	for i = 1, cylinders do
		local found = nil

		if layout == "V" then
			for j = 1, #journalAngles do
				if math.abs(journalAngles[j] - angleOf[i]) < 0.01 then
					found = j
					break
				end
			end
		end

		if found == nil then
			journalAngles[#journalAngles + 1] = angleOf[i]
			found = #journalAngles
		end

		journalOf[i] = found
	end

	local impulse, muffling, mufflerNote = ExhaustImpulse(ModelInfo)

	--ONE DEFINITION, used by both the es_params below and the header comment that reports it.
	--These were two copies of the same expression, and softening only one left every generated
	--file claiming a silencer volume it did not have.
	local silencerVolume = 25.0 + 5.0 * muffling
	local restriction, filterNote = IntakeRestriction(ModelInfo)

	--A milder cam wants a wider lobe separation and less overlap. Automation's setting runs
	--0 to 1; 108 degrees at the racy end to 118 at the mild end covers what road and race
	--engines actually use.
	local lobeSeparation = 118.0 - 10.0 * camProfile

	--Port flow scales with valve area, and valve area with bore. These curves keep the SHAPE
	--of a measured four-valve head and scale its peak, which is far closer than a fixed table
	--and does not pretend to a precision Automation cannot supply.
	local flowScale = (bore / 83.6) * (bore / 83.6) * (intakeValves / 2.0)
	local exhaustScale = (bore / 83.6) * (bore / 83.6) * (exhaustValves / 2.0)

	local out = {}

	local function w(line)
		out[#out + 1] = line
	end

	w("// " .. tostring(Sub(Sub(CarInfo, "PlatformInfo"), "Name")) .. " - "
		.. tostring(Sub(TrimInfo, "Name")))
	w("//")
	w("// GENERATED by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION .. ". Every number below is read from")
	w("// the car unless it says otherwise, so editing this by hand is fine but a re-export")
	w("// will overwrite it.")
	w("//")
	w(string.format("//     %s%d, %.1f mm bore x %.1f mm stroke, %.2f litres",
		layout, cylinders, bore, stroke, displacement * cylinders / 1000.0))
	w(string.format("//     compression %.2f:1, chamber %.1f cc", compression, chamber))
	w(string.format("//     %.0f rpm limit, %.0f rpm idle", limiter, idle))
	w(string.format("//     firing order %s", orderNote))
	w(string.format("//     exhaust: %s = %d, so %s, %.0f L silencer",
		mufflerNote, muffling, impulse, silencerVolume))
	w(string.format("//     intake: %s filter, breathing scaled to %.0f%%",
		filterNote, (1.0 - 0.10 * restriction) * 100.0))
	w(string.format("//     cam profile %.2f -> %.1f degree lobe separation",
		camProfile, lobeSeparation))
	w("//")
	w("// ASSUMED, because Automation does not model them: rod length (1.65 x stroke), piston")
	w("// compression height (0.36 x bore), and the internal masses. None of them moves the")
	w("// note much, and the deck height follows from the first two rather than being a third")
	w("// invention.")
	w("//")
	w("// NO TURBOCHARGER even on a turbocharged car - engine-sim does not model one in any")
	w("// version. That is deliberate rather than missing: turbo noise tracks BOOST, which")
	w("// depends on load and throttle history, so it cannot live in samples indexed by rpm.")
	w("// It is added on the Assetto Corsa side instead, from AC's own boost simulation.")
	w("")
	w('import "engine_sim.mr"')
	w("")
	w("units units()")
	w("constants constants()")
	w("impulse_response_library ir_lib()")
	w("")
	w("label cycle(2 * 360 * units.deg)")
	w("")
	w("private node wires {")

	for i = 1, cylinders do
		w(string.format("    output wire%d: ignition_wire();", i))
	end

	w("}")
	w("")
	w("private node gen_camshaft_builder {")
	w("    input lobe_profile: comp_cams_magnum_11_450_8_lobe_profile();")
	w("    input intake_lobe_profile: lobe_profile;")
	w("    input exhaust_lobe_profile: lobe_profile;")
	w(string.format("    input lobe_separation: %.1f * units.deg;", lobeSeparation))
	w("    input intake_lobe_center: lobe_separation;")
	w("    input exhaust_lobe_center: lobe_separation;")
	w("    input advance: 0.0 * units.deg;")
	w("    input base_radius: 16.0 * units.mm;")
	w("")
	for b = 1, banks do
		w(string.format("    output intake_cam_%d: _intake_cam_%d;", b - 1, b - 1))
		w(string.format("    output exhaust_cam_%d: _exhaust_cam_%d;", b - 1, b - 1))
	end
	w("")
	w("    camshaft_parameters params(advance: advance, base_radius: base_radius)")

	for b = 1, banks do
		w(string.format("    camshaft _intake_cam_%d(params, lobe_profile: intake_lobe_profile)",
			b - 1))
		w(string.format("    camshaft _exhaust_cam_%d(params, lobe_profile: exhaust_lobe_profile)",
			b - 1))
	end

	w("")
	--A CAMSHAFT PAIR PER BANK, with each lobe at the moment its own cylinder fires.
	--
	--The lobe angle is the FIRING TIME, not the journal angle. On an inline those are the
	--same number so the distinction never showed; on a vee they differ by the bank offset,
	--and using the journal angle would put the valves on the wrong stroke for one whole bank.
	--engine-sim's own V8 does exactly this - a separate _exhaust_cam_0/_1 per bank, lobes
	--placed at slot * rot where rot is the firing interval, with the cylinder number in a
	--comment beside each.
	for b = 1, banks do
		w(string.format("    _exhaust_cam_%d", b - 1))

		for i = 1, cylinders do
			if bankOf[i] == b then
				w(string.format(
					"        .add_lobe(360 * units.deg - exhaust_lobe_center + %.1f * units.deg)"
					.. " // cylinder %d", fireAt[i], i))
			end
		end

		w("")
		w(string.format("    _intake_cam_%d", b - 1))

		for i = 1, cylinders do
			if bankOf[i] == b then
				w(string.format(
					"        .add_lobe(360 * units.deg + intake_lobe_center + %.1f * units.deg)"
					.. " // cylinder %d", fireAt[i], i))
			end
		end

		w("")
	end

	w("}")
	w("")
	w("private node gen_head {")
	w("    input intake_camshaft;")
	w("    input exhaust_camshaft;")
	w("    input flip_display: false;")
	w("    alias output __out: head;")
	w("")
	w("    function intake_flow(50 * units.thou)")
	w("    intake_flow")

	local INTAKE = { 0, 58, 103, 156, 194, 214, 228, 236, 240 }
	local EXHAUST = { 0, 46, 82, 120, 149, 163, 173, 178, 181 }

	for i = 1, #INTAKE do
		w(string.format("        .add_flow_sample(%d, %.0f)", (i - 1) * 50,
			INTAKE[i] * flowScale))
	end

	w("")
	w("    function exhaust_flow(50 * units.thou)")
	w("    exhaust_flow")

	for i = 1, #EXHAUST do
		w(string.format("        .add_flow_sample(%d, %.0f)", (i - 1) * 50,
			EXHAUST[i] * exhaustScale))
	end

	w("")
	w("    cylinder_head head(")
	w(string.format("        chamber_volume: %.1f * units.cc,", chamber))
	w(string.format("        intake_runner_volume: %.1f * units.cc,", displacement * 0.29))
	w(string.format("        intake_runner_cross_section_area: %.1f * units.cm2,",
		12.0 * flowScale))
	w(string.format("        exhaust_runner_volume: %.1f * units.cc,", displacement * 0.20))
	w(string.format("        exhaust_runner_cross_section_area: %.1f * units.cm2,",
		9.0 * exhaustScale))
	w("        intake_port_flow: intake_flow,")
	w("        exhaust_port_flow: exhaust_flow,")
	w("        intake_camshaft: intake_camshaft,")
	w("        exhaust_camshaft: exhaust_camshaft,")
	w("        flip_display: flip_display")
	w("    )")
	w("}")
	w("")
	w("public node generated_engine {")
	w("    alias output __out: engine;")
	w("")
	w("    wires wires()")
	w("")
	w("    engine engine(")
	--ModelInfo.Name IS A STRING, not a table with a Name inside it. Reading it as the latter
	--produced the literal text "nil" as the engine's name, and ESRecorder names the folder it
	--records into after that - so a set of samples would have landed in a directory called
	--nil. It only looked correct in testing because the synthetic car built for the test
	--supplied the nested shape this code expected, which is a good reminder that a stub
	--agreeing with the code proves nothing about the game.
	local engineName = Sub(ModelInfo, "Name")

	if type(engineName) ~= "string" or engineName == "" then
		engineName = tostring(Sub(TrimInfo, "Name"))
	end

	--Quotes would end the string literal early and take the rest of the file with them.
	engineName = string.gsub(tostring(engineName), '"', "'")

	w(string.format('        name: "%s",', engineName))
	w(string.format("        starter_torque: %.0f * units.lb_ft,",
		40.0 + displacement * cylinders / 60.0))
	w(string.format("        starter_speed: %.0f * units.rpm,", idle + 100.0))
	w(string.format("        redline: %.0f * units.rpm,", limiter))
	w("        fuel: fuel(max_burning_efficiency: 0.85),")
	w("        hf_gain: 0.01,")
	w(string.format("        noise: %.2f,", intakeNoise / 100.0))
	--CYCLE TO CYCLE VARIATION. engine-sim defaults to 0.5 and every car here has had 0.6, which
	--is left alone - it is what the fleet already sounds like. What moves is the carburettor: one
	--carburettor feeding six cylinders through a wet manifold cannot give them the same mixture,
	--and that unevenness IS the lumpiness people mean by a carburetted engine. A carburettor per
	--cylinder is most of the way back to injection, so it sits between.
	local jitter = 0.6

	if carburetted then
		jitter = 0.75 - 0.10 * ThrottleShare(throttleCount, cylinders)
	end

	w(string.format("        jitter: %.2f,", jitter))
	w("        simulation_frequency: 10000")
	w("    )")
	w("")
	w("    crankshaft c0(")
	w(string.format("        throw: %.2f * units.mm,", stroke / 2.0))

	--Automation reports the flywheel in kilograms; engine-sim wants pounds.
	if flywheel > 0 then
		w(string.format("        flywheel_mass: %.1f * units.lb, // %.2f kg, measured",
			flywheel * 2.20462, flywheel))
	else
		w("        flywheel_mass: 18 * units.lb, // not reported, so a common figure")
	end

	w(string.format("        mass: %.0f * units.lb,", 20.0 + cylinders * 5.0))
	w(string.format("        friction_torque: %.1f * units.lb_ft,",
		2.0 + displacement * cylinders / 900.0))
	w("        moment_of_inertia: 0.22986844776863,")
	w("        position_x: 0.0,")
	w("        position_y: 0.0,")
	w("        tdc: constants.pi / 2")
	w("    )")
	w("")

	for j = 1, #journalAngles do
		w(string.format("    rod_journal rj%d(angle: %.1f * units.deg)", j - 1,
			journalAngles[j]))
	end

	w("")
	w("    c0")

	for j = 1, #journalAngles do
		w(string.format("        .add_rod_journal(rj%d)", j - 1))
	end

	w("")
	w("    piston_parameters piston_params(")
	w(string.format("        mass: %.0f * units.g,", 120.0 + bore * 2.4))
	w("        blowby: k_28inH2O(0.1),")
	w(string.format("        compression_height: %.1f * units.mm,", compHeight))
	w("        wrist_pin_position: 0.0,")
	w("        displacement: 0.0")
	w("    )")
	w("")
	w("    connecting_rod_parameters cr_params(")
	w(string.format("        mass: %.0f * units.g,", 200.0 + bore * 3.4))
	w("        moment_of_inertia: 0.0015,")
	w("        center_of_mass: 0.0,")
	w(string.format("        length: %.1f * units.mm", rodLength))
	w("    )")
	w("")
	w("    cylinder_bank_parameters bank_params(")
	w(string.format("        bore: %.2f * units.mm,", bore))
	w(string.format("        deck_height: %.1f * units.mm", deck))
	w("    )")
	w("")
	--WHAT THE ENGINE SWALLOWS AT THE LIMITER, in CFM: half its displacement every revolution.
	--The intake is sized against this, and so is the floor under the exhaust below.
	local demandCfm = displacement * cylinders / 1000.0 * limiter * 0.01766

	w("    intake intake(")
	--SMALL FOR A CARBURETTOR, ENGINE-SIZED FOR A PLENUM. See the constants above for why 0.27.
	--`carburetted` and `throttles` are read once at the top of this function, so the intake, the
	--runners and the engine's jitter cannot disagree about what feeds the engine.
	local litres = displacement * cylinders / 1000.0
	local plenum = litres

	if carburetted then
		plenum = litres * PLENUM_LITRES_PER_LITRE_CARB

		if plenum < PLENUM_MINIMUM_LITRES then
			plenum = PLENUM_MINIMUM_LITRES
		end
	end

	--A THROTTLE PER CYLINDER HAS NO PLENUM TO SPEAK OF - a stub and a trumpet, not a box - and
	--anything between is between. See IntakeManifoldThrottles and ThrottleShare.
	local share = ThrottleShare(throttleCount, cylinders)

	plenum = plenum + (litres * 0.08 - plenum) * share

	if plenum < PLENUM_MINIMUM_LITRES then
		plenum = PLENUM_MINIMUM_LITRES
	end

	w(string.format("        plenum_volume: %.2f * units.L, // %s", plenum,
		string.format("%s, %s: %.2f of the engine's %.2f L",
			carburetted and "carburettor" or "injection",
			throttleCount <= 0 and "a throttle per cylinder"
				or string.format("%d throttle%s", throttleCount,
					throttleCount == 1 and "" or "s"),
			plenum / (litres > 0.01 and litres or 1.0), litres)))

	--THE PLENUM'S CROSS SECTION WAS A TENTH OF WHAT IT SHOULD BE, whatever the engine.
	--
	--It was `8 + 12 * IntakeSize` square centimetres, which is 8 to 20 - a slider with no
	--reference behind it and no engine size in it at all, so a 1 litre four and an 11.6 litre
	--bus diesel were handed the same 10 cm2 hole to breathe through. Engine simulator's own part
	--library says 100 cm2, on a 454 cubic inch big block - 7.44 L, so 13.4 cm2 per litre - and
	--both intakes it ships say the same. That ratio is the reference now, with Automation's
	--intake slider moving it by a fifth either way and a throttle per cylinder worth more open
	--area than one throttle feeding everything.
	local area = PLENUM_AREA_CM2_PER_LITRE * litres * (1.0 + 0.3 * share)
		* (0.85 + 0.30 * intakeSize)

	if area < 8.0 then
		area = 8.0
	elseif area > 250.0 then
		area = 250.0
	end

	w(string.format("        plenum_cross_section_area: %.1f * units.cm2,", area))
	--THE AIR FILTER, which was previously not modelled at all. Each step of restriction takes a
	--fourteenth off the intake's breathing, which is what a filter physically does and what stops
	--an ordinary road car inhaling like an open trumpet. It was a tenth when it multiplied a
	--number with nothing behind it; against a flow measured from the engine's own demand, three
	--steps of that came to nearly a third of the intake, which is a blocked filter and not a
	--standard one.
	local filter = 1.0 - 0.07 * restriction

	--AND THE FLOW IS THE ENGINE'S OWN APPETITE, not a slider either.
	--
	--`200 + 400 * IntakeSize` gave every engine between 200 and 600 CFM with no reference to how
	--much air it actually wants, so the bus - 11.6 litres - was written at 214 CFM while a 2 litre
	--four could be handed 400. What an engine draws is half its displacement per revolution:
	--
	--    CFM = litres x rpm / 2 / 28.32
	--
	--which is 452 for the bus at its 2200 rpm limit and 137 for a 1.4 litre four at 5500.
	--
	--HOW MUCH MORE THAN THAT THE INTAKE HAS TO PASS WAS MEASURED IN THE SIMULATOR, not reasoned
	--about - `k_carb` is a flow coefficient at a standard pressure drop, not a promise about
	--breathing, so the only way to know what a number means is to run the engine on it. Torque
	--near the top of the range, over a sweep of multiples of that demand:
	--
	--                1.4 L FOUR at 4950     6.0 L SIXTEEN at 5040     11.6 L six at 1980
	--    x0.6             74 Nm                   421 Nm                    356 Nm
	--    x0.9            114                      432  <- best             385
	--    x1.2            148                      426                      398
	--    x1.6            175                      421                      410
	--    x2.2            195                      387                      419
	--    x3.0            200  <- best             371                      423
	--
	--AND THE KNEE IS NOT IN THE SAME PLACE, which is the whole finding. The four wants nearly
	--twice its own demand before it stops being choked; the sixteen is past its best at 1.2 and
	--losing 14% of the top end by 3.0. Cylinder COUNT is what separates them - one intake feeds
	--all of them in engine-sim, and four cylinders draw from it in separate gulps while sixteen
	--draw almost continuously, so a four needs the headroom for its peaks and a sixteen does not.
	--
	--    multiple = 1 + 3.2 / cylinders
	--
	--puts a four at 1.8 and a sixteen at 1.2, which is each one's own measurement. Automation's
	--intake slider then moves it a fifth either way - that is the trade the slider represents,
	--top end against middle - and the filter and a carburettor's own pressure drop come off it.
	local sized = (1.0 + 3.2 / cylinders) * (0.8 + 0.4 * intakeSize)

	if carburetted then
		sized = sized * 0.95
	end

	local cfm = demandCfm * sized * filter

	if cfm < 40.0 then
		cfm = 40.0
	elseif cfm > 2000.0 then
		cfm = 2000.0
	end

	w(string.format("        intake_flow_rate: k_carb(%.0f),", cfm))
	--The runners pass less than the intake does - engine simulator's stock manifold is 300
	--against 650, its performance one 500 - and the intake slider is what moves ours between.
	w(string.format("        runner_flow_rate: k_carb(%.0f),", cfm * (0.46 + 0.31 * intakeSize)))
	--SHORT FOR A CARBURETTOR, LONG FOR A PLENUM, SHORTER AGAIN FOR A THROTTLE PER CYLINDER. See
	--FuelSystemIsCarburetted and IntakeManifoldThrottles. Runner length sets the intake's
	--resonant pitch, so these are audible rather than cosmetic: six inches against eight is a
	--third of an octave.
	local runner = carburetted and CARB_RUNNER_INCHES or INJECTION_RUNNER_INCHES
	local shortest = carburetted and 4.0 or 5.5

	runner = runner + (shortest - runner) * share

	w(string.format("        runner_length: %.1f * units.inch, // %s manifold, %s", runner,
		throttleWord, carburetted and "carburettor" or "injection"))
	--THE IDLE AIR, which was ZERO on every car ever exported.
	--
	--engine-sim's throttle plate never closes fully; `idle_flow_rate` is the air that gets past
	--it at rest, and with none at all an engine at a shut throttle runs on whatever leaks by the
	--plate. Both of engine simulator's own intakes pass 1.0 CFM on a 7.44 litre engine, which is
	--0.134 per litre, and that is what this is.
	--
	--THE PLATE STAYS WHERE IT WAS, THOUGH, and that was worth measuring rather than copying.
	--engine-sim's own intakes sit at 0.975 against our 0.9965 - two and a half percent open
	--against a third of a percent - and on a 1.4 litre four, measured at a shut throttle:
	--
	--    plate 0.9750    +23 Nm at 1924 rpm, -7 Nm at 3300
	--    plate 0.9900    -28 Nm             -42 Nm
	--    plate 0.9965    -29 Nm             -43 Nm
	--
	--At 0.975 the engine is still PULLING with the throttle shut, because two and a half percent
	--of a throttle sized for a big block is most of what a small engine needs. Those are the
	--off-throttle samples: an engine that makes torque on overrun sounds like one being driven,
	--which is the opposite of what the sample is for. The idle air is a fourteenth of a CFM per
	--litre; the plate is what the car coasts on.
	local idleCfm = 0.134 * litres

	if idleCfm < 0.2 then
		idleCfm = 0.2
	end

	w(string.format("        idle_flow_rate: k_carb(%.2f),", idleCfm))
	w("        idle_throttle_plate_position: 0.9965,")
	--HOW FAST THE RUNNERS GIVE UP THEIR VELOCITY, which is the ram effect and the induction
	--note that comes with it. engine-sim defaults to 0.25 and we never set it, so a race intake
	--and an economy one rammed alike. Its own two library intakes are the scale: the stock
	--manifold decays at 1.0, the performance one at 0.1, and Automation's intake names say
	--which a car has.
	local decay = 1.0

	if restriction == 0 then
		decay = 0.1
	elseif restriction == 1 then
		decay = 0.15
	elseif restriction == 2 then
		decay = 0.4
	end

	w(string.format("        velocity_decay: %.2f,", decay))
	--How the pedal maps onto the plate. Both library intakes set 2.0 and ours set nothing, so
	--every generated car has had a linear throttle where engine-sim's own are squared.
	w("        throttle_gamma: 2.0")
	w("    )")
	w("")
	w("    exhaust_system_parameters es_params(")
	--MORE SILENCERS MEANS A BIGGER, TIGHTER EXHAUST. These two keep working after the
	--impulse-response ladder has topped out, which is the whole reason a car with two
	--reverse-flow mufflers can now sound quieter than one with a single stage.
	--
	--BUT THEY COMPOUND, and the first version of this did not account for that. One muffling
	--score drives THREE independent silencers - the impulse response ladder, the silencer
	--volume below, and this restriction - so the effect of a high score is not additive but
	--multiplicative. At the top of the range that produced a reverb impulse response AND a
	--120 litre box AND an outlet choked to 58 percent, all at once.
	--
	--It showed up as engines that were not meaty enough, ORDERED BY THIS SCORE: an I6 at
	--muffling 6 was noticeably thin, a V8 at muffling 3 much less so. Halving the score
	--halved the complaint, which is what identified this rather than the exhaust geometry.
	--The ladder is the mechanism worth keeping - it is the qualitative one - so the two
	--numeric multipliers are what get softened.
	local restrict = 1.0 - 0.03 * muffling

	if restrict < 0.75 then
		restrict = 0.75
	end

	--AND A FLOOR UNDER IT, because Automation's pipe diameter is not always about the engine.
	--
	--The outlet was 150 CFM per inch of `ExhaustDiameter` and nothing else, so what the engine
	--needs to get rid of never entered into it. Measured over the 27 exported cars against their
	--own demand - half the displacement per revolution at the limiter - most sit between 1.0 and
	--2.0 times it, and five sit far under:
	--
	--    the bus, 11.6 L on a 0.62 inch pipe     0.21 x demand
	--    a 6.0 L V16 on 1.75 inch                0.44
	--    a 7.4 L V8 on 2.50 inch                 0.50
	--    a 4.0 L on 2.50 inch                    0.65
	--    the Z-Performance, 3.8 L on 2.75 inch   0.68
	--
	--In the simulator the bus's exhaust was holding it to a THIRD of its torque - 395 Nm at 1980
	--rpm where the same engine with four times the outlet makes 1120. An engine that cannot
	--breathe out does not just make less power, it sounds like it: every pulse fights its way out
	--of a straw, which is the opposite of the big lazy beat a bus should have, and that car is
	--the one reported as sounding like a single cylinder.
	--
	--So the pipe still decides, but it cannot choke the engine below what the engine breathes.
	--The muffling restriction applies to the floor as well - silencers are a real restriction -
	--and every car already at or above its demand is left exactly where it was.
	--
	--CHECKED AGAINST AUTOMATION'S OWN TORQUE, which is the nearest thing to an answer key: with
	--the floor in, the V16 makes 571 Nm in the simulator against the 548 Automation states, and
	--the bus 1170 against 925 - 4% and 21% over, where the bus was 55% UNDER it before. The
	--simulated torque never reaches the car, so this is a check on whether the engine is
	--breathing as Automation says it does, not a number anybody drives.
	local outlet = 150.0 * exhaustDia
	local primary = 110.0 * exhaustDia

	if outlet < demandCfm then
		primary = primary * (demandCfm / outlet)
		outlet = demandCfm
	end

	w(string.format("        outlet_flow_rate: k_carb(%.0f),", outlet * restrict))
	w(string.format("        primary_tube_length: %.1f * units.inch,", 8.0 + 20.0 * headerLength))
	w(string.format("        primary_flow_rate: k_carb(%.0f),", primary))
	w("        velocity_decay: 1.0,")
	--SOFTENED with the restriction above, and for the same reason. 30 + 15x reached 120 L
	--on a six-stage car, larger than any silencer engine-sim's own assets declare except one,
	--and neither stock V8 sets this parameter at all.
	w(string.format("        volume: %.0f * units.L", silencerVolume))
	w("    )")
	w("")
	--ONE EXHAUST PER BANK, WHICH IS WHERE A V8 GETS ITS VOICE.
	--
	--A vee engine's banks each fire at uneven intervals - that unevenness IS the burble, and
	--it only exists if the two banks are heard as separate pipes. Sharing one exhaust system
	--between them averages it away and leaves something that sounds like a big four. Every
	--stock vee in engine-sim's own assets does it this way.
	--AND THE BANKS MUST NOT BE ACOUSTICALLY IDENTICAL.
	--
	--A cross-plane V8's character is the LOW-order content its banks produce by firing at
	--uneven intervals - 180, 270, 180, 90 degrees within each bank, while the engine as a
	--whole fires evenly every 90. If both banks are given the same pipe, their unevenness is
	--merely offset and cancels when the two sum, leaving only the even 90 degree spacing.
	--That is what a FLAT-PLANE V8 sounds like, and it is what a generated V8 sounded like:
	--high and thin, "almost like a flat-plane", on a 5.7 litre revving to 4000.
	--
	--engine-sim's own V8 avoids it by giving the two systems different lengths - 100 inches
	--against 172 - so the banks resonate differently and stay distinguishable. That asymmetry
	--is real: a vee's two banks genuinely do not have equal-length pipes to the tailpipe.
	--
	--Scaled with capacity, keeping the LS's 1.72 ratio, which puts a 5.7 litre at 106 and 182
	--inches - close to the numbers that engine is known to sound right with.
	local pipe = 60.0 + 8.0 * (displacement * cylinders / 1000.0)

	for b = 1, banks do
		w(string.format("    exhaust_system exhaust%d(", b - 1))
		w("        es_params,")

		if banks > 1 then
			w(string.format("        length: %.0f * units.inch,",
				(b == 1) and pipe or (pipe * 1.72)))
		end

		--THIS DOES NOT AFFECT RECORDINGS. Measured, twice: cutting it 20x, from 1.0 to 0.05,
		--changed the recorded samples not at all - same peak of exactly 1.0000, and the same
		--clipped-frame percentage at every matched rpm and throttle, to within run-to-run
		--noise. engine-sim auto-levels its output to a target loudness, so it normalises away
		--any gain set here, clips whatever transients exceed that target, and cannot lift
		--genuinely quiet material to it. That last part is why a heavily muffled engine
		--records with its dynamics intact and a loud one arrives pinned at full scale.
		--
		--So the several percent of clipped frames in every recording is engine-sim's leveller,
		--not our level, and it is not fixable from this file. Kept only because it does still
		--set the balance between banks and the loudness when auditioning live.
		local audio = 0.5 + exhaustNoise / 60.0

		if audio > 1.0 then
			audio = 1.0
		end

		w(string.format("        audio_volume: %.2f,", audio))
		w(string.format("        impulse_response: ir_lib.%s", impulse))
		w("    )")
		w("")
	end
	w("")

	--THE FIRST BANK SITS AT ZERO, and this is not a cosmetic choice.
	--
	--These used to be written symmetrically, at plus and minus half the vee angle, which is
	--how a vee is drawn and how anyone would describe it. But the JOURNAL angles a few
	--hundred lines up are computed as (firing time + bank offset), where the offset is the
	--FULL bank angle for the second bank - so that arithmetic places bank one at zero and
	--bank two at `bankAngle`. Writing the banks symmetrically disagrees with it by half the
	--vee angle, and a piston that is not where its crankpin says it is cannot fire properly.
	--
	--MEASURED, because the two conventions look equally reasonable on paper. Same boxer four,
	--only the bank angles changed:
	--
	--    banks at -90 and +90     -14 Nm at 2500 rpm, and negative everywhere: DEAD
	--    banks at 0 and 180      +122 Nm, which is what the same engine makes as an inline
	--
	--A vee is 90 degrees out rather than 180, so the error is smaller and it still fires -
	--which is why this survived a working V8 and only surfaced on the first boxer. That V8
	--was reported as sounding "almost like a flat-plane", and its banks were 45 degrees away
	--from where its own journals put them.
	for b = 1, banks do
		local angle = 0.0

		if banks == 2 and b == 2 then
			angle = bankAngle
		end

		w(string.format("    cylinder_bank b%d(bank_params, angle: %.1f * units.deg)",
			b - 1, angle))
	end

	w("")

	for b = 1, banks do
		w(string.format("    b%d", b - 1))

		for i = 1, cylinders do
			if bankOf[i] == b then
			w("        .add_cylinder(")
			w("            piston: piston(piston_params, blowby: k_28inH2O(0.1)),")
			w("            connecting_rod: connecting_rod(cr_params),")
			w(string.format("            rod_journal: rj%d,", journalOf[i] - 1))
			w("            intake: intake,")
			w(string.format("            exhaust_system: exhaust%d,", b - 1))
			w(string.format("            ignition_wire: wires.wire%d", i))
			w("        )")
			end
		end

		w("")
	end

	for b = 1, banks do
		w(string.format("    engine.add_cylinder_bank(b%d)", b - 1))
	end

	w("    engine.add_crankshaft(c0)")
	w("")
	w("    gen_camshaft_builder camshaft()")
	w("")

	for b = 1, banks do
		w(string.format("    b%d.set_cylinder_head(", b - 1))
		w("        gen_head(")
		w(string.format("            intake_camshaft: camshaft.intake_cam_%d,", b - 1))
		w(string.format("            exhaust_camshaft: camshaft.exhaust_cam_%d", b - 1))
		w("        )")
		w("    )")
	end

	w("")
	w("    function timing_curve(1000 * units.rpm)")
	w("    timing_curve")

	for i = 0, 7 do
		local rpm = i * 1000.0
		local advance = 12.0 + 22.0 * (1.0 - (0.75 ^ (rpm / 1000.0)))

		w(string.format("        .add_sample(%.0f * units.rpm, %.0f * units.deg)",
			rpm, advance))
	end

	w("")
	w("    engine.add_ignition_module(")
	w(string.format("        ignition_module(timing_curve: timing_curve, rev_limit: %.0f * units.rpm)",
		limiter))

	for slot = 1, cylinders do
		w(string.format("            .connect_wire(wires.wire%d, %.1f * units.deg)",
			order[slot], fireAt[order[slot]]))
	end

	w("    )")
	w("}")
	w("")
	w("// engine-sim will not load an engine without a vehicle and a transmission as well, so")
	w("// these come from the same car. Anything absent falls back to something ordinary.")
	w("private node generated_vehicle {")
	w("    alias output __out:")
	w("        vehicle(")
	w(string.format("            mass: %.0f * units.kg,",
		NumberOr(Sub(Sub(TrimInfo, "Results"), "Weight"), 1400)))
	w("            drag_coefficient: 0.32,")
	w("            cross_sectional_area: (1.83 * units.m) * (1.20 * units.m),")
	w(string.format("            diff_ratio: %.4f,",
		NumberOr(Sub(Sub(TrimInfo, "Gearbox"), "FinalDrive"), 4.0)))
	w("            tire_radius: 0.31 * units.m,")
	w("            rolling_resistance: 200")
	w("        );")
	w("}")
	w("")
	w("private node generated_transmission {")
	w("    alias output __out:")
	w("        transmission(max_clutch_torque: 300 * units.lb_ft)")

	local ratios = Sub(Sub(TrimInfo, "Gearbox"), "GearRatios")
	local wrote = 0

	if type(ratios) == "table" then
		for i = 1, 10 do
			local r = NumberOr(ratios[i], 0)

			if r > 0.05 then
				w(string.format("        .add_gear(%.4f)", r))
				wrote = wrote + 1
			end
		end
	end

	if wrote == 0 then
		w("        .add_gear(3.0)")
		w("        .add_gear(1.8)")
		w("        .add_gear(1.3)")
		w("        .add_gear(1.0)")
		w("        .add_gear(0.8)")
	end

	out[#out] = out[#out] .. ";"
	w("}")
	w("")
	w("public node main {")
	w("    set_engine(generated_engine())")
	w("    set_vehicle(generated_vehicle())")
	w("    set_transmission(generated_transmission())")
	w("}")

	return JoinLines(out), capacityNote .. string.format(
		"%s%d %.2fL, %.1f:1, %.0f rpm, firing %s, %s exhaust -> %s",
		layout, cylinders, displacement * cylinders / 1000.0, compression, limiter,
		orderNote, mufflerNote, impulse)
end


------------------------------------------------------------------------------------
-- Electric cars
------------------------------------------------------------------------------------
--
--AUTOMATION HAS NO ELECTRIC CAR. It models a combustion engine and nothing else: across five
--full API dumps (~2200 lines each, limit 20000, so nothing was truncated) there is not one
--motor, battery or electric field. The word "electric" appears once, in `PowerSteering`.
--
--WHAT IT HAS INSTEAD IS A MARKER IN THE DESCRIPTION. `!ev!` anywhere in
--`CarInfo.TrimInfo.Description` means "treat this car as electric". That is not a guess: it is
--the convention Automation's OWN BeamNG exporter reads, and the only two markers it knows are
--`!ev!` and `!police!`. So the car still has a real engine in Automation, and an exporter that
--honours the marker has to convert that engine into a motor.
--
--AND A SECOND MARKER OF OUR OWN, `!ev2!`, WHICH DIFFERS ONLY IN THE GEARING. Both make the same
--electric car in every other respect, and both size the tall gear the same way - to hold the
--combustion car's top speed exactly. `!ev!` then stops there and ships ONE gear, which is what
--an electric car has. `!ev2!` adds a short first gear below it for the launch, at the cost of
--being a two-speed. `ElectricGearingMode` is the only place the difference is visible;
--everything else asks `CarIsElectric` and gets the same answer from either.
--
--A car tagged `!ev2!` is NOT electric to Automation's BeamNG exporter, which looks for `!ev!`
--and will not find it. Tag with `!ev!` for a car that has to work in both.
--
--THE DESCRIPTION ALREADY CARRIES OTHER MARKERS - the user writes `~prop:82,steering,...~` in it
--for BeamNG - so this must find `!ev!` inside a longer string and must not disturb the rest.
local function DescriptionOf(CarCalculator)
	local text = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Description")

	if type(text) ~= "string" then
		return ""
	end

	return text
end


--WHICH MESH A `~prop:` MARKER MEANS.
--
--A marker names a POSITION in `TrimInfo.Fixtures` (`~prop:282,steering,...~` is the 283rd entry,
--BeamNG numbers them from zero). The meshes Automation hands the DLL are named
--`FX_EFixtureType__EFT_<type>_<n>_<sub>`, and `<n>` is NOT that position - it took four wrong
--guesses to establish what it is:
--
--    ~prop:73 -> mesh _73_0      a number plate on the rear bumper
--    ~prop:82 -> no mesh 82      indices ran 0..121 with no 82
--    per-type ordinal            max 344, but indices reach 572
--    a sparse fixture table      measured dense: 351 entries exactly
--
--**IT COUNTS INSTANCES, NOT DEFINITIONS.** A MIRRORED fixture is one entry in the list and TWO
--meshes, left and right. On the car this was worked out on: 351 fixtures, 223 of them mirrored,
--574 instances - against mesh indices spanning 0..572 with 571 of the 573 slots used. The few
--missing are fixtures that produce no visible mesh.
--
--The mirror test is Automation's own, from its BeamNG exporter, and all three parts matter. The
--centreline one is what makes it come out right: a fixture ON the centreline has no twin, so it
--spends ONE slot however its mirror flag reads. Counting the flag alone gave 259 mirrored and
--610 instances - close enough to look right and wrong by 37.
--THE CENTRE OF MASS HEIGHT, SUMMED FROM AUTOMATION'S OWN MASS BREAKDOWN.
--
--NOT `CalculateDynamicCG(0).h_cg`, which this used and which is wrong. `TrimInfo.CachedCG`
--carries seventeen named mass vectors - chassis, engine, driver, unsprung, interior and the
--rest - and they are the figures Automation itself builds its published numbers from. Summing
--them reproduces `CachedCG.WeightDistribution` to five decimal places on both cars tested:
--40.904402 against 40.904402, and 59.341832 against 59.341832. That is the check that says the
--sum is being done right, and it costs nothing to keep believing.
--
--Against that, `h_cg` came out 100 mm low on one car and 61 mm on another - always low, never
--by the same amount, so not a datum that could be corrected with a constant.
--
--AND AUTOMATION'S OWN EXPORTER NEVER READS `h_cg`. It calls `CalculateDynamicCG(0)` for
--`WeightDistribution` and nothing else, taking mass geometry from `CachedCG.AllVectors` - the
--same vectors summed here. A field the tool that ships with the game does not use for this is
--not the field to build a car's centre of mass on.
--
--This matters well beyond ride height: hCG sets `GRAPHICS_OFFSET`, `BASEY`, both roll centre
--heights and the aero heights. Sixty to a hundred millimetres too low makes every exported car
--far too reluctant to roll.
--
--Z IS MEASURED FROM THE WHEEL CENTRE PLANE, which is why the radius is added back. Both unsprung
--vectors sit at exactly Z=0, and on the gauge car the driver lands at 40 cm and the roof mass at
--63.7 cm in a car 97 cm tall - all three consistent with that plane and with nothing else.
function CentreOfGravityHeight(CarCalculator)
	local trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local vectors = Sub(Sub(trim, "CachedCG"), "AllVectors")

	--The average of the two axles: a single Z=0 plane cannot be both wheel centres when the
	--radii differ, and the average is the only reading that does not favour one end.
	local tyres = Sub(trim, "TyreDetails")
	local front = NumberOr(Sub(Sub(tyres, "Front"), "OverallDiameter"), 620) * 0.0005
	local rear = NumberOr(Sub(Sub(tyres, "Rear"), "OverallDiameter"), 620) * 0.0005
	local radius = (front + rear) * 0.5

	if type(vectors) == "table" and pairs ~= nil then
		local mass, moment = 0, 0

		local counted = SafeCall(function()
			for _, vector in pairs(vectors) do
				local m = NumberOr(Sub(vector, "Mass"), 0)

				mass = mass + m
				moment = moment + m * NumberOr(Sub(vector, "Z"), 0)
			end

			return true
		end)

		--A car whose vectors did not add up to a mass is not one to divide by.
		if counted ~= nil and mass > 1 then
			return radius + moment / mass * 0.01
		end
	end

	--Only if the breakdown is not there at all. Kept because it is what every export used
	--until now, so a car that somehow lacks CachedCG comes out no worse than it did.
	return NumberOr(Sub(SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0), "h_cg"), 0.45)
end


local function FixtureIsMirrored(fixture)
	local offset = NumberOr(Sub(fixture, 2), 0)

	return Sub(fixture, 11) == true
		and tostring(Sub(fixture, 14)) ~= "EFixtureType::EFT_EXHAUST"
		and (offset < -0.001 or offset > 0.001)
end


--A MARKER NAMES A LIST POSITION, and that is ALL this can honestly return.
--
--It used to convert the position into a mesh index here by counting instances - one slot for a
--plain fixture, two for a mirrored one. **That cannot work, and the alignment proves it.** Laying
--the fixture list against the mesh indices the DLL actually receives, matched up by type:
--
--    HEADLIGHT   1 fixture  -> 4 meshes
--    HEADLIGHT   1 fixture  -> 2 meshes
--    TAILLIGHT   2 fixtures -> 8 meshes
--    INTERIOR    8 fixtures -> 8 meshes
--
--A fixture produces one, two or four meshes and nothing in the list says which. The count that
--seemed to confirm the rule on a 351-fixture car (574 predicted against 573 seen) was errors
--cancelling out across a big enough sample; on a 65-fixture car it predicted 89 against 95.
--
--**What IS true is that the ORDER matches exactly** - the sequence of types down the fixture list
--is the same sequence the meshes arrive in. So the position is sent over as itself and the DLL,
--which is the only side holding both lists, aligns them run by run.
--WHERE THE FIXTURE ACTUALLY SITS, which is where it turns.
--
--Fields 2, 3 and 4 of a fixture are its placement in centimetres, as (lateral, forward, up).
--This is the number Automation's own BeamNG exporter pivots a prop on, and it is NOT the
--translation baked into the mesh's matrix: that one is the middle of the TEMPLATE. Measured
--on the gauge test car, the two differ by the offset from a needle's hub to the middle of its
--blade - 14 mm on the boost needle, 15 mm on the rev counter, and 181 mm along the column on
--the steering wheel.
--
--Verified rather than assumed: taking the hub position measured out of the finished model and
--comparing it against this field agreed to 0.4 mm on the rev counter and 0.2 mm on the boost
--gauge, on two needles whose blades lie at different angles.
--
--Fields 5, 6 and 7 are its rotation in degrees and 8, 9, 10 its scale, neither of which is
--needed here - the DLL reads orientation from the mesh matrix, which it has already fitted.
--WHICH FIXTURES THE CAR HAS MARKED AS MIRRORS, by painting a panel `AC_MIRROR`.
--
--No Automation-side mod needed. A paint carries the name the user typed, and a fixture records
--which paint is on each of its panels, so naming a paint `AC_MIRROR` and putting it on the glass
--marks that fixture without inventing anything:
--
--    PaintParameters.Paints.<guid>[1]  the name the user typed
--    fixture[15]                       panel name -> paint guid
--
--Both were read off a real export before this was written; the guid on the test car's mirror
--panel_4 matches the guid whose name is `AC_MIRROR`.
--
--IT MARKS THE FIXTURE, NOT THE PANEL. A panel cannot be followed to a mesh - Automation exposes
--no table from a material guid to a material NAME, and the DLL sees materials only by their own
--name - so the DLL still picks which mesh of the fixture is the glass. That was never the weak
--part: the fill-ratio test tells glass from bezel reliably. Choosing the FIXTURE is what it
--could not do, and this settles it.
--
--The name is matched case-insensitively and the type is not checked, so any fixture can be a
--mirror - which is the point, since a mirror built out of some other fixture type is invisible
--to the type test.
--THE SAME QUESTION FOR ANY PAINT NAME. `AC_MIRROR` was the first; `AC_INFO` marks the fixture
--whose screen carries CSP's Android Auto head unit. One lookup, so the two cannot drift apart.
function PaintedFixturePositions(CarCalculator, paintName)
	local wanted = string.lower(paintName)
	local trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local paints = Sub(Sub(trim, "PaintParameters"), "Paints")
	local fixtures = Sub(trim, "Fixtures")

	if type(paints) ~= "table" or type(fixtures) ~= "table" or pairs == nil then
		return nil
	end

	--Every paint with that name. More than one is allowed; a car can have several.
	local marked = {}
	local any = false

	SafeCall(function()
		for guid, paint in pairs(paints) do
			local name = Sub(paint, 1)

			if type(name) == "string" and string.lower(name) == wanted then
				marked[guid] = true
				any = true
			end
		end

		return true
	end)

	if not any then
		return nil
	end

	local found = {}
	local i = 1

	while true do
		local fixture = Sub(fixtures, i)

		if fixture == nil then
			break
		end

		local panels = Sub(fixture, 15)

		if type(panels) == "table" then
			local wears = false

			SafeCall(function()
				for _, guid in pairs(panels) do
					if marked[guid] then
						wears = true
					end
				end

				return true
			end)

			if wears then
				found[#found + 1] = i
			end
		end

		i = i + 1

		if i > 5000 then
			break
		end
	end

	if #found == 0 then
		return nil
	end

	return found
end


--HOW MUCH FLAKE EACH PAINT CARRIES, keyed by the colour the DLL will see.
--
--Automation keeps a paint's colour as HSV in LINEAR light and its flake as a scalar beside it:
--
--    Paints.<guid>[2].CarBaseColor.Value   H, S, V, A
--    Paints.<guid>[2].MasterFlake.Value    0 upwards; 2 is the strongest seen
--
--THE DLL NEVER SEES A PAINT, only the materials wearing one, so the colour is the join between
--them. The material tint it reads is the sRGB encoding of that linear colour - checked on the
--saturated paints of a real car, where LavaMetallic's HSV(3, 1, 1) is linear FF0D00 and arrives
--as FF3F00, and AC_MIRROR, AC_INFO and Seta all land on their sRGB values too. So each paint is
--sent as that hex, and the DLL matches its materials by tint.
--
--WHY THE FLAKE IS WORTH CARRYING. It is most of what makes a metallic paint look like one: the
--reported car's body is "LavaMetallic" at flake 2, and in AC it came out as a flat bright orange
--against the deep metallic orange Automation renders. The colour was never wrong - the flake was
--simply absent.
--A PAINT'S COLOUR AS THE DLL WILL SEE IT: the sRGB hex of its linear base colour, which is the
--tint its materials arrive wearing. Lifted out of PaintFlakes so the shine can be keyed the same
--way - two readers keyed differently would match different materials, which is a bug waiting.
function PaintColourHex(params)
	local colour = Sub(Sub(params, "CarBaseColor"), "Value")

	if type(colour) ~= "table" then
		return nil
	end

	--sRGB, the standard encoding, so the hex matches the tint the DLL is given
	local function encode(u)
		if u <= 0.0031308 then
			return u * 12.92
		end

		return 1.055 * u ^ (1.0 / 2.4) - 0.055
	end

	local h = NumberOr(Sub(colour, "H"), 0) % 360
	local sat = NumberOr(Sub(colour, "S"), 0)
	local val = NumberOr(Sub(colour, "V"), 0)

	--HSV to RGB, the sector form. Automation's H is in degrees.
	local c = val * sat
	local x = c * (1 - math.abs((h / 60) % 2 - 1))
	local m = val - c
	local r, g, b = 0, 0, 0

	if h < 60 then r, g, b = c, x, 0
	elseif h < 120 then r, g, b = x, c, 0
	elseif h < 180 then r, g, b = 0, c, x
	elseif h < 240 then r, g, b = 0, x, c
	elseif h < 300 then r, g, b = x, 0, c
	else r, g, b = c, 0, x end

	return string.format("%02X%02X%02X",
		math.floor(encode(r + m) * 255 + 0.5),
		math.floor(encode(g + m) * 255 + 0.5),
		math.floor(encode(b + m) * 255 + 0.5))
end


function PaintFlakes(CarCalculator)
	local paints = Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
		"PaintParameters"), "Paints")

	if type(paints) ~= "table" or pairs == nil then
		return nil
	end

	local found = {}

	SafeCall(function()
		for _guid, paint in pairs(paints) do
			local params = Sub(paint, 2)
			local flake = NumberOr(Sub(Sub(params, "MasterFlake"), "Value"), 0)
			local hex = flake > 0.001 and PaintColourHex(params) or nil

			if hex ~= nil then
				--The strongest wins where two paints share a colour: a flake that is there and
				--should not be reads as a shinier car, one missing reads as the wrong paint.
				if found[hex] == nil or flake > found[hex] then
					found[hex] = flake
				end
			end
		end

		return true
	end)

	return found
end


--HOW SHINY EACH PAINT IS, keyed the same way - see PaintFlakes for why the colour is the join.
--
--Open item, reported before 2026-09-21: shine and colour read differently from Automation's own
--render. The shine half of that was never carried at all. Automation keeps it beside the flake:
--
--    Paints.<guid>[2].Base Shininess.Value      every paint has one
--    Paints.<guid>[2].editable_Roughness.Value  only the paints that offer the slider
--
--and the exporter gave every paint one fleet-median gloss instead - a satin car and a mirror
--finish came out identical. Both numbers are sent raw. What AC does with them is decided on the
--DLL side, RELATIVE to the other paints on the same car, because nothing here says what scale
--Automation's sliders are on; the geometry report prints them so that can be settled by looking
--at a real car rather than by guessing.
function PaintShine(CarCalculator)
	local paints = Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
		"PaintParameters"), "Paints")

	if type(paints) ~= "table" or pairs == nil then
		return nil, nil
	end

	local shine, rough = {}, {}

	SafeCall(function()
		for _guid, paint in pairs(paints) do
			local params = Sub(paint, 2)
			local hex = PaintColourHex(params)

			if hex ~= nil then
				local s = Sub(Sub(params, "Base Shininess"), "Value")
				local r = Sub(Sub(params, "editable_Roughness"), "Value")

				--The shiniest wins where two paints share a colour, as the flake does: the
				--DLL can only tell them apart by their tint, and they are one paint to it.
				if type(s) == "number" and (shine[hex] == nil or s > shine[hex]) then
					shine[hex] = s
				end

				if type(r) == "number" and (rough[hex] == nil or r < rough[hex]) then
					rough[hex] = r
				end
			end
		end

		return true
	end)

	return shine, rough
end


--FIXTURES PLACED FREELY IN 3D, as list positions - field 22 of a fixture.
--
--Any fixture, of any category, can either conform to the body or be placed freely in 3D (the
--user, 2026-12-01), and only conforming ones are cut by the body's stamp. Field 22 is the one
--that separates them on the Z-Performance's 512 fixtures: true on all 42 of the 3D category, the
--mirror, the bumper bars and the free-placed rear wing; false on every grille, vent, scoop and
--headlight. CONFIRMED by experiment the same day: two saves of one car differing only in an
--aerial switched from 2D to 3D differ in exactly one fixture field - field 22, false -> true.
function FreeFixturePositions(CarCalculator)
	local fixtures = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Fixtures")

	if type(fixtures) ~= "table" then
		return nil
	end

	local found = {}
	local i = 1

	while true do
		local fixture = Sub(fixtures, i)

		if fixture == nil or i > 5000 then
			break
		end

		if Sub(fixture, 22) == true then
			found[#found + 1] = i
		end

		i = i + 1
	end

	return found
end


function MirrorFixturePositions(CarCalculator)
	return PaintedFixturePositions(CarCalculator, "AC_MIRROR")
end


function PropFixturePivot(CarCalculator, position)
	local fixtures = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Fixtures")

	if type(fixtures) ~= "table" or type(position) ~= "number" or position < 1 then
		return nil
	end

	local fixture = Sub(fixtures, position)

	if type(fixture) ~= "table" then
		return nil
	end

	local x = Sub(fixture, 2)
	local y = Sub(fixture, 3)
	local z = Sub(fixture, 4)

	if type(x) ~= "number" or type(y) ~= "number" or type(z) ~= "number" then
		return nil
	end

	--AND ITS ROTATION, which for an INTERIOR fixture is the only place the orientation exists.
	--
	--Automation conforms an interior fixture before handing it over, so its mesh arrives already
	--in body space with an IDENTITY matrix - confirmed by printing the derived basis into the
	--geometry report, which came back exactly 1,0,0 / 0,1,0 / 0,0,1 for the steering wheel while
	--the exhaust, an exterior fixture, derives a real direction from the same code. So there is
	--nothing to recover from the matrix and the rake of a steering column has to come from here.
	--
	--Field 5 is the rake. On the test car the wheel reads -14.99 with the other two at 0 and
	---179.6, a flip; the needles read 45 and 90 in field 6, which is exactly the difference in
	--how their blades lie in the dial, so 6 is the roll about the fixture's own normal.
	local rx = Sub(fixture, 5)
	local ry = Sub(fixture, 6)
	local rz = Sub(fixture, 7)

	--AND WHETHER IT IS MIRRORED, because one such fixture is TWO parts on the car and both of
	--them move. Only one entry exists in the list for the pair.
	return { x = x, y = y, z = z,
		mirrored = FixtureIsMirrored(fixture),
		rx = type(rx) == "number" and rx or 0,
		ry = type(ry) == "number" and ry or 0,
		rz = type(rz) == "number" and rz or 0 }
end


function PropMeshIndex(CarCalculator, position)
	local fixtures = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Fixtures")

	if type(fixtures) ~= "table" or type(position) ~= "number" or position < 1 then
		return nil
	end

	if Sub(fixtures, position) == nil then
		return nil
	end

	return position
end


--THE FIXTURE TYPES IN ORDER, for the DLL to align its own list against.
--
--Consumed like `__exporter_geometry.ini` and never written out. One line per fixture, nothing but
--the type: it is the only thing both sides can see, and it is enough, because the two sequences
--run in the same order.
function FixtureTypeList(CarCalculator)
	local fixtures = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Fixtures")

	if type(fixtures) ~= "table" then
		return nil
	end

	local out = {}
	local i = 1

	while true do
		local fixture = Sub(fixtures, i)

		if fixture == nil then
			break
		end

		--THE TYPE, WHETHER IT IS MIRRORED, AND WHERE IT SITS: `KIND [M] x y z`, centimetres.
		--
		--THE POSITION IS WHAT MAKES THE ALIGNMENT HONEST. Type alone is only a landmark while
		--the types differ, and on a car built out of 3D fixtures they do not: 565 of 571 meshes
		--the same, so every seek matches at the pointer and the walk becomes plain counting -
		--which drifts at every fixture that made more than one mesh. The Rolypoly's steering
		--wheel, fixture 283 of 351, came out as mesh 471.
		--
		--A position cannot drift. The DLL holds each mesh's own placement, so with this it can
		--match the two lists on WHERE THINGS ARE rather than on how many of them it expected.
		local kind = string.gsub(tostring(Sub(fixture, 14)), "EFixtureType::EFT_", "")

		out[#out + 1] = kind
			.. (FixtureIsMirrored(fixture) and " M" or "")
			.. string.format(" %.3f %.3f %.3f",
				NumberOr(Sub(fixture, 2), 0),
				NumberOr(Sub(fixture, 3), 0),
				NumberOr(Sub(fixture, 4), 0))
		i = i + 1

		if i > 5000 then
			break
		end
	end

	if #out == 0 then
		return nil
	end

	return JoinLines(out)
end


--WHICH WAY THE WHEEL TURNS, out of the marker's ROTATION AXIS.
--
--Fields 3, 4 and 5 are the axis the fixture spins about, and cars genuinely differ:
--
--    2000R      -0.0, 1.0, 0.0     about +Y
--    MS5        -0.0, 1.0, 0.0     about +Y
--    parade float -0.0, 0.0, -1.0  about -Z
--
--**The sign is the direction.** The float's wheel turns the wrong way in Automation and in
--BeamNG - left goes right - and the user wants AC to match, because matching the other two is
--what "correct" means for a car that was built that way on purpose. A negative axis is how that
--car says so, and it is already written down; nothing needs inventing.
--
--The dominant component is taken rather than a fixed one, because which axis carries the
--rotation is the fixture's own business and clearly varies.
local function SteeringAxisSign(body)
	local parts = {}

	for word in string.gmatch(body, "([^,]+)") do
		parts[#parts + 1] = word
	end

	local best, sign = 0, 1

	for i = 3, 5 do
		local value = tonumber(parts[i])

		if value ~= nil then
			local size = value < 0 and -value or value

			if size > best then
				best = size
				sign = value < 0 and -1 or 1
			end
		end
	end

	return sign
end


--THE STEERING WHEEL, if this car declares one. Only `steering` is understood; other functions
--are left for later rather than half-handled now.
--EVERY `~prop:` MARKER ON THE CAR, parsed once.
--
--    ~prop:<pos>,<function>,<rot x,y,z>,<trans x,y,z>,<min>,<max>,<offset>,<mult>~
--
--ROTATIONS ARE DEGREES, not a unit axis - established from the community tool that writes these
--(AutoBeamAnimationGenerator). Min and Max are the FUNCTION's own range, so an rpm gauge reads
--0..6000 and a steering wheel -900..900. The dominant rotation component gives both how far the
--part swings and, by its sign, which way.
--
--THE FUNCTION NAME IS NOT AN ENUM. BeamNG looks it up in `electrics.values` and animates nothing
--if it is missing, so Automation never validates it either. Only the names AC can actually drive
--are acted on here; anything else is read and ignored rather than guessed at.
function PropMarkers(CarCalculator)
	local text = DescriptionOf(CarCalculator)
	local found = {}
	local at = 1

	while true do
		local from, to = string.find(text, "~prop:", at, true)

		if from == nil then
			break
		end

		local close = string.find(text, "~", to + 1, true)

		if close == nil then
			break
		end

		local fields = {}

		for word in string.gmatch(string.sub(text, to + 1, close - 1), "([^,]+)") do
			fields[#fields + 1] = word
		end

		--THE NUMBER AUTOMATION SHOWS LABELS THE BOX BELOW IT, so the item a marker means sits
		--one further down the list than the number reads. Confirmed by the user against
		--Automation's own fixture panel: the row marked 57 is the text fixture sitting above
		--the first gauge, and that gauge is list position 58.
		--
		--CORRECTED HERE, where the field is read, and nowhere else. The first attempt added it
		--to the stored value only - and the mesh lookup a line below had already been done with
		--the raw number, so half the code saw one answer and half the other. One correction at
		--the point of reading; everything downstream then agrees by construction.
		--
		--It was read the other way round for a while and seemed to work on one car, but that car
		--was also going through a broken instance count - two errors cancelling, neither right.
		local position = tonumber(fields[1])
		local name = fields[2]

		if position ~= nil then
			position = position + 1
		end

		if position ~= nil and type(name) == "string" then
			--The biggest of the three rotations is the one the part actually swings through.
			--WHICH axis as well as how far: a spinner needs the axis written out, and a gauge
			--needs only the magnitude and the direction. Fields 3,4,5 are X,Y,Z.
			local swing, sign, axis = 0, 1, 3

			for i = 3, 5 do
				local value = tonumber(fields[i])

				if value ~= nil then
					local size = value < 0 and -value or value

					if size > swing then
						swing = size
						sign = value < 0 and -1 or 1
						axis = i - 2
					end
				end
			end

			--AND HOW FAR IT SLIDES WHILE IT TURNS. Fields 6, 7 and 8 are the marker's TRANSLATION,
			--and this exporter has never read them - the note beside the format called them
			--"unused by anything here", which was true only because nothing we exported moved.
			--
			--A BUS DOOR IS A PLUG DOOR: it swings and slides at the same time, and the tester's
			--markers say so, carrying 0.2 in the third slot against a 90 degree turn. The SIZE
			--and the SIGN are taken here; the direction is the panel's own normal, which the
			--writer measures - the same reasoning as the hinge, and for the same reason: the letter
			--names an axis of the FIXTURE, and what that is in the car depends on how the fixture
			--was placed.
			--
			--THE SIGN IS KEPT. It was thrown away, which made every slide go one way whatever the
			--marker said. Positive is OUTWARD along the part's face before it turns, and the push
			--turns with the part - see extension/handbrake.lua - so a negative marker slides the
			--other way, as it would in BeamNG.
			local slide, slideSize = 0, 0

			for i = 6, 8 do
				local value = tonumber(fields[i])

				if value ~= nil then
					local size = value < 0 and -value or value

					if size > slideSize then
						slideSize = size
						slide = value
					end
				end
			end

			found[#found + 1] = {
				name = string.lower(name),
				slide = slide,
				position = position,
				mesh = PropMeshIndex(CarCalculator, position),
				pivot = PropFixturePivot(CarCalculator, position),
				swing = swing,
				sign = sign,
				axis = axis,
				low = tonumber(fields[9]) or 0,
				high = tonumber(fields[10]) or 0,
			}
		end

		at = to + 1
	end

	--A SLOT EACH FOR THE SPINNERS, decided HERE so everything downstream agrees.
	--
	--A car can name several. The Rolypoly names two `rpmspin` fixtures, and both used to be
	--handed the one `SPIN_RPM` node: the second silently replaced the first in the geometry
	--channel and in `extra_animations.ini`, so one of the two never turned and nothing said so.
	--
	--The name and the channel key are worked out together and written onto the marker, because
	--the writer that names the node and the ini that tells AC to turn it must not each derive
	--it separately - that is the same two-copies-of-a-rule trap that has bitten this exporter
	--before. The first of each kind keeps its plain name so existing cars are unchanged.
	local counted = {}

	--THE ACTIVE WING TAKES ITS OWN SLOT, and there is exactly one of it.
	--
	--It is not a spinner and not a gauge: it holds a POSITION that AC picks from the wing's
	--aerodynamic angle. The slot is claimed here anyway, because a slot is only how the mesh gets
	--lifted out of BODY into a node of its own - what then moves that node is a separate question
	--answered by wing_animations.ini.
	--
	--ONE, not six. A spinner gets numbered copies because a car can carry several fans; a second
	--active wing would need a second aero wing in aero.ini to drive it from, and the exporter
	--writes three. The first marker wins and a second is left alone rather than given a node that
	--nothing would ever turn.
	for i = 1, #found do
		local marker = found[i]

		if marker.name == "wing" and marker.mesh ~= nil and counted.WING == nil then
			counted.WING = true
			marker.object, marker.slot = "ACTIVE_WING", "WING"
		end
	end

	for i = 1, #found do
		local marker = found[i]
		local object = PROP_SPINNERS[marker.name]

		if object ~= nil then
			local key = marker.name == "rpmspin" and "SPINRPM" or "SPINFAN"

			--CAPPED AT WHAT THE WRITER HAS SLOTS FOR. Handing out a name beyond the table
			--would not fail - the DLL simply would not recognise the key and the part would
			--quietly never turn, which is the failure this whole change exists to remove.
			local SPINNER_SLOTS = 6

			local function claim()
				local n = (counted[object] or 0) + 1

				if n > SPINNER_SLOTS then
					return nil, nil
				end

				counted[object] = n

				if n > 1 then
					return object .. "_" .. n, key .. n
				end

				return object, key
			end

			marker.object, marker.slot = claim()

			--A MIRRORED FIXTURE IS TWO PARTS AND BOTH TURN. It is one entry in the list, so it
			--claims a second slot here for its other side; the DLL finds that side by looking
			--for the mesh sitting at the same place with its X reflected.
			if marker.pivot ~= nil and marker.pivot.mirrored then
				marker.mirrorObject, marker.mirrorSlot = claim()
			end
		end
	end

	--AND THE PARTS THE PARKING BRAKE MOVES, claimed the same way. A bus carries six door
	--leaves, so these are numbered from the first one exactly as the spinners are.
	for i = 1, #found do
		local marker = found[i]

		if PROP_HANDBRAKE[marker.name] ~= nil and marker.object == nil then
			--Capped at what the writer has slots for; a name beyond the table would not fail,
			--the DLL would simply not recognise the key and the part would never move.
			local HANDBRAKE_SLOTS = 8

			local function claimBrake()
				local n = (counted.PBRAKE or 0) + 1

				if n > HANDBRAKE_SLOTS then
					return nil, nil
				end

				counted.PBRAKE = n

				if n > 1 then
					return "PBRAKE_" .. n, "PBRAKE" .. n
				end

				return "PBRAKE", "PBRAKE"
			end

			marker.object, marker.slot = claimBrake()

			if marker.pivot ~= nil and marker.pivot.mirrored then
				marker.mirrorObject, marker.mirrorSlot = claimBrake()
			end
		end
	end

	return found
end


--WHICH AC GAUGE EACH FUNCTION DRIVES, and the name its needle gets in the model.
--
--`data/analog_instruments.ini` turns a named object by `ZERO + STEP x value`, which is the same
--arrangement `STEER_HR` uses - so a gauge needs no CSP and no new machinery, only a name and a
--section. Measured across the fleet, these are the sections AC actually reads:
--
--    [RPM_INDICATOR]    51 cars      [WATER_TEMP]       17
--    [SPEED_INDICATOR]  42           [TURBO_INDICATOR]   8
--    [FUEL_INDICATOR]   34           [OIL_TEMP]          5
--
--`rpm` and `rpmTacho` both mean the tachometer; the tool that writes these markers offers both.
--
--EVERY OTHER FUNCTION IS DELIBERATELY ABSENT. throttle, clutch, gear, the lighting set and the
--spins have no native equivalent in AC at all - driving them means a CSP script updating meshes
--every frame, which is a different and much larger job than naming an object.
PROP_GAUGES = {
	--`unit` converts the marker's degrees-per-unit into degrees per unit of what AC feeds the
	--gauge. The marker is written for BeamNG, and the two do not agree everywhere:
	--
	--  wheelspeed  BeamNG carries METRES PER SECOND - confirmed in its own gauge code, which
	--              divides by it and comments the result `l/(s*(m/s)) = l/m`. AC's speed
	--              indicator is km/h, so a degree per m/s is a degree per 3.6 km/h.
	--  turboboost  the marker's -10..30 is psi; AC's turbo gauge reads bar.
	--  rpm, temps  the same unit on both sides.
	--
	--  fuel        the marker is BeamNG's `fuel`, the tank's FRACTION 0..1 (acTweaker writes it
	--              that way). AC's fuel indicator is fed LITRES - measured across the 30 installed
	--              cars that set one, STEP x MAX_FUEL gives full-tank sweeps of 17 to 180 degrees,
	--              median 74, which only works in litres. Left at a factor of 1, a 120 degree
	--              gauge on a 75 litre tank swung 9000 degrees: reported as the needle going
	--              crazy. So the step is divided by the tank - see `perTank`.
	{ names = { "rpm", "rpmtacho" }, key = "RPM",   object = "ARROW_RPM",
		section = "RPM_INDICATOR", unit = 1.0 },
	{ names = { "wheelspeed" },      key = "SPEED", object = "ARROW_SPEED",
		section = "SPEED_INDICATOR", unit = 1.0 / 3.6 },
	{ names = { "fuel" },            key = "FUEL",  object = "ARROW_FUEL",
		section = "FUEL_INDICATOR", unit = 1.0, perTank = true },
	{ names = { "watertemp" },       key = "WATER", object = "ARROW_WATER",
		section = "WATER_TEMP", unit = 1.0 },
	{ names = { "turboboost" },      key = "TURBO", object = "ARROW_TURBO",
		section = "TURBO_INDICATOR", unit = 14.5038 },
	{ names = { "oiltemp" },         key = "OIL",   object = "ARROW_OIL",
		section = "OIL_TEMP", unit = 1.0 },
}


--data/analog_instruments.ini - the needles.
--
--AC turns a named object to `ZERO + STEP x value`, in degrees. A marker states how far the needle
--swings and over what range of the underlying value, so:
--
--    STEP = swing / (high - low)      degrees per unit
--    ZERO = -STEP x low               so the needle rests on its low mark rather than at zero
--
--The sign comes from the marker too, because a gauge that sweeps the wrong way is as wrong as a
--steering wheel that does - and it is the same field that says so.
--
--What AC's turbo gauge value reads with no boost at all, in bar - see the ZERO note below.
TURBO_GAUGE_REST_BAR = 1.0

--The speed needle's curve, filled in by AnalogInstrumentsIni - see the note on the top of the
--dial there. Read by DoExport, which is the only place that can write a second file.
ANALOG_SPEED_CURVE = nil


function AnalogInstrumentsIni(markers)
	local out = {}
	local wrote = 0

	ANALOG_SPEED_CURVE = nil

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Needles named by `~prop:` markers in the car's Automation description."
	out[#out + 1] = "; AC turns each object to ZERO + STEP x value, in degrees."
	out[#out + 1] = ""

	for i = 1, #markers do
		local marker = markers[i]
		local gauge = PropGaugeFor(marker.name)
		local span = marker.high - marker.low

		if gauge ~= nil and marker.mesh ~= nil and span > 0 and marker.swing > 0 then
			--THE MARKER'S ROTATION IS DEGREES PER UNIT, NOT THE TOTAL SWEEP. Read the other way
			--round at first, which inverted every gauge: a turbo marker of 4.5 over -10..30 came
			--out as "5 degrees over 40 units" instead of 4.5 x 40 = 180 degrees of sweep.
			--
			--Three of the user's own markers settle it - each gives a textbook sweep this way and
			--nonsense the other:
			--
			--    turboBoost  4.5 x 40 units   = 180 degrees
			--    wheelspeed  3.6 x 75 m/s     = 270 degrees
			--    steering    1.0 x 1800       = 1800, which is the +/-900 the marker states
			--
			--So STEP is the rotation itself, converted into AC's unit for that gauge.
			local step = marker.sign * marker.swing * (gauge.unit or 1.0)

			out[#out + 1] = string.format("[%s]", gauge.section)
			out[#out + 1] = string.format(
				"; %s: %.3f deg per unit over %.0f..%.0f, so %.0f degrees of sweep",
				marker.name, marker.swing, marker.low, marker.high, marker.swing * span)
			--ZERO AND MIN_VALUE ARE IN AC'S UNITS, NOT THE MARKER'S.
			--
			--AC turns the needle to ZERO + STEP x value, so all three have to be talking about
			--the same unit. `step` above has already been converted - the boost marker's 4.5
			--degrees per PSI became 65.27 per bar - while `marker.low` is still the marker's
			--own -10 psi. Multiplying the two parked the boost needle at -652 degrees instead
			--of 0, which is a whole turn and most of another: reported as the needle starting
			--from the wrong end, and easy to mistake for a direction fault.
			--
			--The two conversions cancel, so ZERO is the UNCONVERTED step against the marker's
			--own minimum. MIN_VALUE has no such luck and is converted outright.
			--ZERO IS 0, AND MIN_VALUE IS THE FLOOR OF WHAT AC CAN ACTUALLY FEED.
			--
			--The needle rests where it was MODELLED, and that rest position is value 0 - a
			--BeamNG prop turns from its drawn pose, and every gauge here that reads correctly
			--has ZERO=0. Deriving ZERO from the marker's minimum was a second attempt at the
			--boost gauge and it left the needle 45 degrees out: right idea for a dial whose
			--needle is drawn at its own minimum, wrong for one drawn at zero.
			--
			--AND AC HAS NO VACUUM. Its boost runs 0 to max, so a dial marked from -10 psi is
			--showing a range the game never produces. Writing that negative straight through
			--as MIN_VALUE made this the only negative one in the fleet - all 7 installed cars
			--that set it use 0 - and a floor below what the game can send is either ignored or
			--subtracted, neither of which leaves the needle where the marker meant.
			--
			--USE_BAR names the unit outright rather than trusting a default, because STEP above
			--is degrees per BAR: the boost marker's 4.5 per psi became 65.27 per bar.
			local acLow = marker.low / (gauge.unit or 1.0)

			if acLow < 0 then
				acLow = 0
			end

			--AND AC'S BOOST GAUGE READS ABSOLUTE PRESSURE, ONE ATMOSPHERE AT REST.
			--
			--Reported on the R271, 2026-09-13: a needle modelled on the dial's 0 psi mark sat on 15
			--psi with the car at rest - a quarter turn on a 6 degree-per-psi dial, which is 1.03 bar,
			--one atmosphere. The exported needle was measured and rests exactly where Automation drew
			--it, so the offset is in the value AC feeds, not in the geometry. ZERO takes that one bar
			--back off, so the needle rests where it was drawn and reads boost above atmospheric, as
			--the marker's own scale does.
			if gauge.section == "TURBO_INDICATOR" then
				out[#out + 1] = string.format("ZERO=%.6f", -step * TURBO_GAUGE_REST_BAR)
			else
				out[#out + 1] = "ZERO=0"
			end

			--PER LITRE, from the tank the exporter page set. The tank size only reaches the DLL,
			--so the division happens there; the fallback is the undivided figure, which only a
			--DLL without the tank key would ever write. MIN_VALUE's 0 is empty either way.
			if gauge.perTank then
				out[#out + 1] = string.format("; tank of @@GEO:FUEL_MAX|50@@ litres")
				out[#out + 1] = string.format("STEP=@@GEODIV:FUEL_MAX|%.6f@@", step)
			else
				out[#out + 1] = string.format("STEP=%.6f", step)
			end
			out[#out + 1] = "OBJECT_NAME=" .. gauge.object
			out[#out + 1] = "OBJECT_NAME_MAX="
			out[#out + 1] = string.format("MIN_VALUE=%.4f", acLow)

			--AND THE TOP OF THE DIAL, WHICH NOTHING WAS STOPPING.
			--
			--MIN_VALUE holds the bottom and there is no MAX_VALUE: one car in the library writes
			--that key and acs.exe does not contain the string, so it does nothing. Reported
			--2026-09-17: a 320 km/h speedo whose needle carries on round past 320.
			--
			--WHAT AC DOES HAVE IS A LOOKUP TABLE, and its curves hold their end values, so a table
			--ending at the dial's maximum pins the needle there. Two forms, and the fleet uses each
			--in its own place: an inline LUT= on the rpm, water and fuel dials (32 cars), and a
			--data/analog_speed_curve.lut file for the speedo (23 cars). Both are written as the
			--straight line the gauge already follows, so BELOW the maximum nothing changes whichever
			--AC reads - the table only decides what happens past the end, where today the needle
			--keeps turning.
			--
			--The fuel gauge is left alone: its span IS the tank, and AC cannot put in more than that.
			local acHigh = marker.high / (gauge.unit or 1.0)
			local zero = (gauge.section == "TURBO_INDICATOR")
				and -step * TURBO_GAUGE_REST_BAR or 0

			if not gauge.perTank and acHigh > acLow then
				if gauge.section == "SPEED_INDICATOR" then
					ANALOG_SPEED_CURVE = string.format("%.1f|%.2f\n%.1f|%.2f",
						acLow, zero + step * acLow, acHigh, zero + step * acHigh)
				else
					out[#out + 1] = string.format("LUT=(%.3f=%.2f|%.3f=%.2f)",
						acLow, zero + step * acLow, acHigh, zero + step * acHigh)
				end
			end

			if gauge.section == "TURBO_INDICATOR" then
				out[#out + 1] = "USE_BAR=1"
			end
			out[#out + 1] = ""

			wrote = wrote + 1
		end
	end

	if wrote == 0 then
		return nil
	end

	return JoinLines(out)
end


--WHICH FUNCTIONS ARE A SPINNING PART rather than a needle, and what AC can do about them.
--
--`extra_animations.ini`'s `[ROTATING_OBJECT_n]` turns a named object continuously about an axis:
--
--    NAME=FAN   RPM=6000   AXIS=-1,0,0
--
--**THE RATE IS A CONSTANT.** It is not linked to engine speed, so `rpmspin` becomes "this thing
--turns" rather than "this thing turns faster as you rev". That is a real limitation and worth
--knowing, but a fan that spins at one speed reads far better than a fan welded still - the
--Brabham's own fan is written exactly this way.
--
--The rate used is the engine's PEAK TORQUE rpm: a representative running speed, taken from the
--car rather than picked, so a lazy engine's fan turns slower than a screamer's.
PROP_SPINNERS = { rpmspin = "SPIN_RPM", radiatorfanspin = "SPIN_FAN" }


--WHAT THE PARKING BRAKE MOVES. BeamNG's own name for the lever, and the one the bus reported
--against uses on all six of its door leaves - pull the handbrake and the doors open.
--
--AC has no channel for it: `extra_animations.ini` spins a part at a fixed rate and
--`analog_instruments.ini` turns one from six named quantities, none of which is the handbrake.
--So the DLL writes `extension/handbrake.lua` and CSP turns the node from `car.handbrake`, the
--same field the parking-brake warning lamp already reads.
PROP_HANDBRAKE = { parkingbrake = "PBRAKE", handbrake = "PBRAKE" }


function ExtraAnimationsIni(markers, spinRpm)
	local out = {}
	local wrote = 0

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Continuously turning parts, named by `~prop:` markers."
	out[#out + 1] = ";"
	out[#out + 1] = "; AC turns these at a FIXED rate - it has no way to tie one to engine speed -"
	out[#out + 1] = "; so the rate below is the engine's peak torque rpm, a representative"
	out[#out + 1] = "; running speed taken from this car rather than a constant."
	out[#out + 1] = ""

	for i = 1, #markers do
		local marker = markers[i]
		local object = marker.object

		if object ~= nil and PROP_SPINNERS[marker.name] ~= nil and marker.mesh ~= nil then
			--ALWAYS LOCAL Z, because the exporter BUILDS the node's frame that way.
			--
			--`AXIS` is read in the node's OWN space, not the car's. Measured on the Brabham,
			--whose `FAN` node carries a basis of its own: `AXIS=-1,0,0` there is that node's
			--local X, and the fan disc under it is 0.51 m across and 0.17 thick about exactly
			--that direction. Read as a car-space axis it would have the fan facing sideways.
			--
			--So the marker's own axis letter must NOT be written here. It named an axis of the
			--car in BeamNG's convention, the DLL has already mapped it and made it the node's
			--local Z, and re-stating it in a third space is what left a dial spinner turning
			--about world up. The only thing left to say is which way round.
			--NEGATED, because AC spins it against the marker. Its own sign rather than a
			--property of the axis mapping: the gauges next door are right with the mapping
			--untouched, which the speedo settles by reading 240 at a true 120 km/h when it
			--was flipped. So AC's sense lives with each consumer that has a sign to carry it.
			local ax = { 0, 0, -marker.sign }

			local names = { object }

			if marker.mirrorObject ~= nil then
				names[#names + 1] = marker.mirrorObject
			end

			for n = 1, #names do
				out[#out + 1] = string.format("[ROTATING_OBJECT_%d]", wrote)
				out[#out + 1] = string.format("; %s", marker.name)
				out[#out + 1] = "NAME=" .. names[n]
				out[#out + 1] = string.format("RPM=%.0f", spinRpm)
				out[#out + 1] = string.format("AXIS=%d,%d,%d", ax[1], ax[2], ax[3])
				out[#out + 1] = ""

				wrote = wrote + 1
			end
		end
	end

	if wrote == 0 then
		return nil
	end

	return JoinLines(out)
end


function PropGaugeFor(name)
	for i = 1, #PROP_GAUGES do
		local gauge = PROP_GAUGES[i]

		for j = 1, #gauge.names do
			if gauge.names[j] == name then
				return gauge
			end
		end
	end

	return nil
end


function SteeringMeshIndex(CarCalculator)
	--Reads the shared parse rather than walking the description again: two parsers of one
	--format drift apart, and the sign rule in particular took three attempts to get right.
	local markers = PropMarkers(CarCalculator)

	for i = 1, #markers do
		if markers[i].name == "steering" then
			return markers[i].mesh, markers[i].sign, markers[i].axis
		end
	end

	return nil
end


--TWO MARKERS, ONE ANSWER TO "IS THIS ELECTRIC".
--
--`!ev!` is Automation's own marker and the one its BeamNG exporter reads. `!ev2!` is ours: the
--same car, geared the other way. Everything else about an electric car - the motor curve, the
--missing clutch, the missing shifter, the digital dash - is identical under both, so this
--question has one answer and only the GEARING asks which marker it was.
--
--The two strings cannot be confused with each other. `!ev2!` does not contain `!ev!` as a
--substring (`!`,`e`,`v`,`2`,`!` against `!`,`e`,`v`,`!`), so a plain find for one never matches
--the other and the order the two are tested in does not matter.
--
--Case-insensitive: `!EV!` is plainly the same intent, and nothing else in a description looks
--like this. `find` with plain=true because `!` is not a Lua pattern character but the rest of a
--description may well contain ones that are.
function ElectricGearingMode(CarCalculator)
	local text = string.lower(DescriptionOf(CarCalculator))

	if text == "" then
		return nil
	end

	if string.find(text, "!ev2!", 1, true) ~= nil then
		return "twospeed"
	end

	if string.find(text, "!ev!", 1, true) ~= nil then
		return "beamng"
	end

	return nil
end


function CarIsElectric(CarCalculator)
	return ElectricGearingMode(CarCalculator) ~= nil
end


--THE MOTOR CURVE IS MEASURED ACROSS TEN CARS, AND THE FIRST VERSION WAS MEASURED ACROSS ONE.
--
--**THE ONE WAS A CITY CAR AND WHAT GOT COPIED WAS ITS SPEED LIMITER.** The original shape came
--from `kamui_honda_e`, the only readable EV in the library at the time. Its power holds to 0.80 of
--the rev range and then falls off a cliff - 43% of peak at 0.90, 25% at 0.95, 16% at the ceiling.
--That is not a motor running out of breath. **The Honda e is electronically limited to 145 km/h,
--and killing the top of the rev range is how a mod author enforces that.** Built into this
--exporter it became a limiter every electric car carried, on top of whatever Automation said.
--
--It was caught by driving rather than by reading: the user reported not reaching top speed. The
--gear puts the motor's CEILING at the car's top speed, which is exactly where that curve has
--thrown its power away - 66 kW against roughly 240 kW of drag on the GR3, so the car ran out
--about 30 km/h short and sat there.
--
--TEN EVs, SPLIT BY WHAT THEY ARE. Power as a percentage of peak, by rev fraction:
--
--                          0.50  0.60  0.70  0.80  0.90  0.95  1.00
--    yangwang_u9   2219kW   95%   98%  100%  100%   99%   97%   92%
--    rimac_nevera   516kW   58%   64%   71%   80%   90%   95%  100%
--    jaguar_cx75    440kW  100%   97%   95%   88%   79%   72%    0%
--    speirling      437kW   65%   87%   99%   96%   84%   68%   22%
--    tesla_roadster 215kW   99%   89%   82%   77%   75%   74%   72%
--    ---------------------------------------------------------------
--    honda_e         98kW  100%   87%   76%   72%   43%   25%   16%   <- what we copied
--
--The performance cars HOLD THEIR POWER to the ceiling; the ones that collapse are road cars with
--a limiter in them. Where a curve reads 0% at exactly 1.00 that is a single rev-limiter point,
--not a decline - AC has its own LIMITER and does not need one drawn into the torque table.
--
--(`mg_cyberster` is in the fleet and is excluded: 6% of peak at 0.95, alone among the performance
--cars, which is the Honda e's fault in a stronger form. A tenth car, `vw_94_idr_18`, reports 19 kW
--peak for a 500 kW car, so its scale is wrong even though its shape - flat to 0.95 - agrees.)
--
--SO THE CURVE IS BUILT FROM THE POWER PROFILE, not from a torque line. The performance median is
--followed: rising to a peak at 0.60-0.65, holding within a few per cent to 0.80, and easing to
--0.74 at the ceiling instead of 0.16. Torque is then power divided by rpm, normalised so the
--constant-torque region below the corner reads 1.000 - which is what a real motor does and what
--every one of these luts shows at low revs.
local ELECTRIC_MOTOR_CURVE = {
	{ 0.00, 1.000 }, { 0.05, 1.000 }, { 0.10, 1.000 }, { 0.15, 1.000 },
	{ 0.20, 0.979 }, { 0.25, 0.967 }, { 0.30, 0.944 }, { 0.35, 0.917 },
	{ 0.40, 0.885 }, { 0.45, 0.852 }, { 0.50, 0.808 }, { 0.55, 0.750 },
	{ 0.60, 0.694 }, { 0.65, 0.641 }, { 0.70, 0.589 }, { 0.75, 0.533 },
	{ 0.80, 0.479 }, { 0.90, 0.394 }, { 0.95, 0.346 }, { 1.00, 0.308 },
}

--Where that curve makes its peak power, as a fraction of (peak torque x max rpm). **It moves with
--the curve and the two must be changed together**: peak torque is solved from it so that the car
--keeps the peak power Automation states, so a stale value here does not reshape the motor, it
--makes the whole car the wrong power.
local ELECTRIC_POWER_POINT = 0.65 * 0.641

--AC's only EV revs to 10000. A car whose engine screams to 10400 should not get the same motor
--as a diesel, and the redline is the only thing Automation tells us about the car's character,
--so the ceiling is scaled by it against an ordinary 7000 rpm engine - then clamped, because a
--1500 rpm truck engine must not produce a motor that will not turn.
local ELECTRIC_BASE_RPM = 10000
local ELECTRIC_BASE_ENGINE_RPM = 7000
local ELECTRIC_MIN_RPM = 8000
local ELECTRIC_MAX_RPM = 20000

--AUTOMATION REPORTS POWER IN KILOWATTS. `Results.PeakPower` reads 432.1 on a car whose own
--ui_car.json says 580 bhp, and 432.1 kW is 579.6 hp. Checked a second way: peak torque 484.6 Nm
--at 6300 rpm is 319.7 kW, and the value at the power peak reproduces the torque curve exactly.
--kW = Nm x rpm / 9549. Worth stating because the BeamNG exporter does this arithmetic in
--HORSEPOWER, with the constant 7127, and borrowing that number here would make every electric
--car 34% too powerful.
local NM_RPM_PER_KW = 9549


--ROTATING INERTIA, AND IT IS THE WHOLE SHIFT PROBLEM.
--
--Every shift changes the motor's speed by the gear step in one movement, and something has to
--supply that change: on an upshift the motor is slowed and dumps its energy into the drivetrain,
--on a downshift the WHEELS drag it up to speed. Both arrive at the contact patch as
--`I x alpha x gear x final / radius`, and both were leaving black lines on the road.
--
--    I=0.108, 110 ms up      587 Nm at the motor  ->  1.79 g at the tyre
--    I=0.108, 170 ms down    380 Nm              ->  1.97 g
--
--A tyre puts down about 1.0-1.3 g. The shift was asking for nearly twice that, so it did not
--slip a little - it locked or spun outright, whichever direction it was going.
--
--WHY THE MEASURED 0.108 WAS NOT EVIDENCE. It was copied from `kamui_honda_e`, and **that car is
--a single-speed - it never shifts**, so nothing about it ever tests this number. Its value is
--unconstrained by anything observable, and carrying it into a car that DOES shift is borrowing a
--figure from a context where it had no consequence. That is a different thing from measuring.
--
--What it should be: AC's INERTIA is the whole rotating assembly referred to the crank. On a
--piston engine that is crank, flywheel, clutch and every rod and piston; on a motor it is one
--rotor. Real traction-motor rotors sit around 0.02-0.05 kg m2, which is where this lands.
--
--AND IT SCALES, because a flat constant cannot be right for both a 76 kW city motor and a 432 kW
--race one. Square root of power: a bigger rotor is heavier AND wider, but not in proportion.
--HOW LOUD AN ELECTRIC CAR IS against a combustion one, as an amplitude multiplier. About 13 dB
--down, which is roughly where a drive unit sits against an engine as a source of noise. The one
--number to move if electric cars come out too loud or too quiet; nothing else depends on it.
local ELECTRIC_QUIET = 0.22

local ELECTRIC_INERTIA_AT_100KW = 0.035
local ELECTRIC_INERTIA_MIN = 0.020
local ELECTRIC_INERTIA_MAX = 0.100


function ElectricInertia(motor)
	if type(motor) ~= "table" or motor.peakPowerKw <= 0 then
		return ELECTRIC_INERTIA_AT_100KW
	end

	--`^ 0.5` rather than SquareRoot(), which is a local declared a thousand lines further down
	--and so not in scope here. The operator needs no library, which is the reason that helper
	--exists in the first place - the math library is not proven to be in this sandbox.
	local inertia = ELECTRIC_INERTIA_AT_100KW * (motor.peakPowerKw / 100) ^ 0.5

	if inertia < ELECTRIC_INERTIA_MIN then
		inertia = ELECTRIC_INERTIA_MIN
	elseif inertia > ELECTRIC_INERTIA_MAX then
		inertia = ELECTRIC_INERTIA_MAX
	end

	return inertia
end

--AC needs a nonzero floor or it will try to stall a car that cannot stall.
local ELECTRIC_MINIMUM_RPM = 1000

--REGEN, TAKEN FROM THE MEASURED CAR RATHER THAN GUESSED.
--
--`kamui_honda_e` coasts at 118 Nm at 10000 rpm against 275 Nm peak - 43%. The first version of
--this used 25% with a flat 250 Nm cap, on the theory that a scaled 43% would be too much for a
--race motor. That theory was wrong in the only way that matters: the user drove it and reported
--the engine braking as barely there and indistinguishable from a piston engine's. A number
--invented to guard against a problem nobody had, replacing one that was measured.
--
--BOUNDED BY POWER, NOT BY A CONSTANT. A motor regenerating is the same machine running backwards,
--so what it can absorb is set by its own power rather than by a number picked in the abstract.
--The library car sits at 1.09x its peak power when coasting at the limiter, so the bound is set
--just above that: it leaves a road EV exactly where the measured one is and only trims motors
--whose torque would otherwise brake harder than they can drive.
local ELECTRIC_REGEN_FRACTION = 0.43
local ELECTRIC_REGEN_POWER_LIMIT = 1.1


--TWO SPEEDS - THE `!ev2!` PATH. See where the gears are written for why one gear cannot do
--both, and see the note below it for why `!ev!` is a single gear instead.
--
--THE STEP IS A COMPROMISE AND WAS MOVED ONCE. At 2.0 the launch was reported as much improved
--and the shift itself as poor, which is the same number pulling both ways: the step IS the
--launch gain, and it is also the factor the motor's speed changes by in one movement. Halving
--the revs of a light car in one step is a shock however quickly it is done.
--
--1.7 keeps most of the launch (+70% against a single gear) and takes a third off the jolt. It
--also widens the range where a downshift is legal - the motor may not be thrown past its ceiling,
--so second can only drop to first below top-speed/step, which is 128 km/h at 1.7 against 109 at
--2.0. **This is the one number to move if the balance is still wrong**, and moving it up trades
--shift quality for launch, not for top speed - that is fixed by second gear and does not change.
local ELECTRIC_GEAR_STEP = 1.7

--AND THE SHIFT IS GIVEN TIME TO HAPPEN. Automation's figure comes from the gearbox it modelled
--and landed at 47 ms here, which is quicker than any real change and leaves the whole speed
--change to be taken in one bite. A real two-speed electric car takes a good deal longer than
--that and manages the torque across it. Down is slower than up because it is the harder
--direction: the motor has to be dragged UP to the new speed rather than allowed to fall.
--Raised with the inertia fix: the jolt is inversely proportional to how long the change is
--given, so the two are the same lever pulled from opposite ends. A real two-speed electric car
--takes roughly this long.
local ELECTRIC_SHIFT_UP_MS = 200
local ELECTRIC_SHIFT_DOWN_MS = 280


--WHY `!ev!` IS ONE GEAR AND NOT AUTOMATION'S OWN BEAMNG RULE.
--
--BeamNG's rule is easy to state and was implemented first. Its exporter leaves the gearbox
--completely alone - every ratio Automation gave the car is kept - and replaces only the FINAL
--DRIVE, with a flat 7.45 whatever the car's own was. Read from `ProcessCarData.lua`:
--`isEV and 7.45 or diffRatio`, written into both `$finaldrive_f` and `$finaldrive_r`. Nothing
--anywhere else in that exporter alters a ratio for an electric car.
--
--7.45 IS NOT AN ARBITRARY NUMBER. It is a real single-speed EV reduction: a Model 3 runs 9.0,
--a Leaf 8.19, an i3 9.7. BeamNG is turning the final drive into the EV's one reduction gear.
--
--BUT IT ONLY WORKS WITH THE GEARBOX STILL THERE, and an electric car should not have six gears.
--Collapsing BeamNG's setup to a single ratio was measured across all nine exported cars and
--both ways of doing it fail:
--
--  keep the car's top gear, FINAL 7.45  -> top speed lands between 0.89x and 1.29x, and on
--    seven of the nine the result is TALLER than the two-speed's tall gear, so the launch this
--    was supposed to fix gets worse rather than better.
--  a direct 1.000 gear, FINAL 7.45      -> top speed between 0.59x and 1.39x. A car geared to
--    59% of its own top speed is not a car anyone asked for.
--
--The spread is the whole problem: 7.45 is paired in BeamNG with a motor ceiling far above ours
--(our motor tops out at 10/7 of the engine's redline), so the number cannot be lifted away from
--the rest of that setup. A rule whose answer depends that strongly on the donor car's diff is
--not a rule, and following it here would be copying a number instead of the reasoning behind it.
--
--SO THE SINGLE GEAR IS SIZED THE ONLY WAY THAT HOLDS ACROSS THE FLEET - to top speed. There is
--no free launch hiding in the gearing either: the geared-out speed was compared against
--Automation's own `Results.TopSpeed` on every car and the slack is 1.00 to 1.04, so Automation
--gears its cars to within a few per cent of what they can actually pull. Shortening the gear
--costs top speed one for one, and that is a trade to make on purpose, not by accident.


function ElectricRegenTorque(motor)
	local torque = motor.peakTorque * ELECTRIC_REGEN_FRACTION

	--Braking power at the reference rpm, in kW, held to the motor's own.
	local ceiling = motor.peakPowerKw * ELECTRIC_REGEN_POWER_LIMIT * NM_RPM_PER_KW / motor.maxRpm

	if torque > ceiling then
		torque = ceiling
	end

	return torque
end


--The motor that replaces the engine. Peak POWER is preserved - that is the one figure the user
--chose and can see - and everything else follows from the measured curve.
function CACExporter.ElectricMotor(Results)
	local redline = NumberOr(Sub(Results, "MaxRPM"), 7000)
	local peakPowerKw = NumberOr(Sub(Results, "PeakPower"), 0)

	if peakPowerKw <= 0 then
		return nil
	end

	local maxRpm = redline / ELECTRIC_BASE_ENGINE_RPM * ELECTRIC_BASE_RPM

	if maxRpm < ELECTRIC_MIN_RPM then
		maxRpm = ELECTRIC_MIN_RPM
	elseif maxRpm > ELECTRIC_MAX_RPM then
		maxRpm = ELECTRIC_MAX_RPM
	end

	--Solve the curve for the torque that puts the car's real peak power at the power point.
	local peakTorque = peakPowerKw * NM_RPM_PER_KW / (ELECTRIC_POWER_POINT * maxRpm)

	return {
		maxRpm = maxRpm,
		peakTorque = peakTorque,
		peakPowerKw = peakPowerKw,
		--WHERE THE POWER PEAK NOW SITS, which moved with the curve above. Read by the car page's
		--graph and by the shift points, so leaving it at the old 0.50 would have the file
		--disagreeing with its own torque table.
		powerRpm = 0.62 * maxRpm,
		redline = redline,
		rpmRatio = maxRpm / redline,
	}
end


--The motor curve as (rpm, Nm) pairs. Both power.lut and the car page's graph come from here,
--so the number the driver feels and the number the page shows cannot drift apart.
--HOW MUCH POWER IS LEFT AT THE CEILING, as a fraction of the motor's peak.
--
--This exists because the gearing comment used to claim "top speed is unchanged" and that claim
--was WRONG. The gear puts the motor's CEILING at the combustion car's top speed, which is a
--statement about rpm and road speed only - it says nothing about whether the car has the power to
--get there. On the GR3 the motor makes 412 kW at 7429 rpm and **66 kW at its 14857 rpm ceiling,
--16% of peak**, against roughly 240 kW of drag at that speed. The car runs out about 30 km/h
--short and sits there.
--
--So the file now reports this number instead of asserting something untrue. A motor that holds
--its power to the ceiling reads near 100% and the old claim would have been fair; this one does
--not, and the driver should be able to see that in the file rather than discover it on a straight.
function ElectricCeilingPowerFraction(motor)
	local points = CACExporter.ElectricMotorPoints(motor)
	local peak, ceiling = 0, 0

	for i = 1, #points do
		local rpm, torque = points[i][1], points[i][2]
		local power = rpm * torque

		if power > peak then
			peak = power
		end

		--The last point IS the ceiling: the curve is built from fractions of maxRpm ending at 1.
		if i == #points then
			ceiling = power
		end
	end

	if peak <= 0 then
		return nil
	end

	return ceiling / peak
end


function CACExporter.ElectricMotorPoints(motor)
	local out = {}

	if type(motor) ~= "table" then
		return out
	end

	for i = 1, #ELECTRIC_MOTOR_CURVE do
		local pair = ELECTRIC_MOTOR_CURVE[i]

		out[#out + 1] = { motor.maxRpm * pair[1], motor.peakTorque * pair[2] }
	end

	return out
end


--REGEN THAT WORKS LOW DOWN, which the coast reference cannot do.
--
--`COAST_REF` ramps LINEARLY from zero to its figure at the reference rpm, so it is weakest
--exactly where an electric car's regen should be strongest - at 3000 rpm of a 14286 rpm motor it
--delivers a fifth of its number. That is backwards, and it is what "engine braking barely there"
--was describing. There is no fixing it by turning the number up: to get a useful figure low down
--the value at the ceiling would have to be brutal.
--
--AC ALREADY HAS THE RIGHT MECHANISM AND A REAL CAR USES IT. `ers.ini`'s `[KINETIC] COAST_CURVE`
--takes a lookup table, so the torque can be FLAT. `kamui_honda_e` runs both at once: the coast
--reference for drag at speed, and a flat 20 Nm of ERS underneath it from 500 to 5000 rpm before
--tapering away. This does the same.
--
--SIZED BY THE DECELERATION IT PRODUCES rather than copied. The library car's 20 Nm is 7.3% of
--its peak torque, but it is a road car with gentle regen. Here the flat figure is set so lifting
--off pulls about 0.15 g in the tall gear at speed, which is what one-pedal driving feels like -
--and on the car this was measured against that lands near 15% of peak torque, twice the road
--car's. Tune this one number if it is too much or too little; nothing else depends on it.
local ELECTRIC_REGEN_FLAT = 0.15

--Flat across the working range, then released so it is not still dragging at the ceiling where
--the coast reference is already at full strength and the two would fight.
local ELECTRIC_REGEN_SHAPE = {
	{ 0.00, 0.00 }, { 0.03, 1.00 }, { 0.35, 1.00 },
	{ 0.50, 0.75 }, { 0.70, 0.35 }, { 1.00, 0.00 },
}


function CACExporter.BuildElectricRegenLut(motor)
	if type(motor) ~= "table" then
		return nil
	end

	local flat = motor.peakTorque * ELECTRIC_REGEN_FLAT
	local out = {}

	for i = 1, #ELECTRIC_REGEN_SHAPE do
		local pair = ELECTRIC_REGEN_SHAPE[i]

		out[#out + 1] = string.format("%.0f|%.1f", motor.maxRpm * pair[1], flat * pair[2])
	end

	return JoinLines(out)
end


--NO BOOST FROM THE ERS, deliberately. The motor's whole output is already in power.lut, and
--anything here would be added ON TOP of it - the car would make more power than Automation says
--it does, which is the one number this conversion exists to preserve. The ERS is present for its
--coast curve alone.
function CACExporter.BuildElectricErsTorqueLut(motor)
	if type(motor) ~= "table" then
		return nil
	end

	return JoinLines({ "0|0", string.format("%.0f|0", motor.maxRpm) })
end


function CACExporter.BuildElectricErsIni(motor)
	if type(motor) ~= "table" then
		return nil
	end

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; REGENERATIVE BRAKING ONLY. The motor's drive is in power.lut; this file"
	out[#out + 1] = "; exists because its coast curve can be FLAT and engine.ini's cannot."
	out[#out + 1] = ";"
	out[#out + 1] = "; If this car ever misbehaves, DELETING THIS FILE reverts it completely -"
	out[#out + 1] = "; the drivetrain does not depend on anything in here."
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=1"
	out[#out + 1] = ""
	out[#out + 1] = "[KINETIC]"
	out[#out + 1] = "; Recovery under braking. Modest: the point is the feel, not a lap-time"
	out[#out + 1] = "; energy budget, and this car's store is deliberately never consumed."
	out[#out + 1] = "CHARGE_K=0.0002"
	out[#out + 1] = "TORQUE_CURVE=kers_torque.lut"
	out[#out + 1] = "COAST_CURVE=kers_coast.lut"
	out[#out + 1] = "DISCHARGE_TIME=80000"
	out[#out + 1] = "HAS_BUTTON_OVERRIDE=0"
	out[#out + 1] = "MAX_KJ_PER_LAP=10000000000000"
	out[#out + 1] = "DEFAULT_CONTROLLER=0"
	out[#out + 1] = "; Regen already slows the driven axle, so the rear brakes give a little back."
	out[#out + 1] = "BRAKE_REAR_CORRECTION=0"
	out[#out + 1] = ""
	out[#out + 1] = "; No heat recovery - there is no turbo and no exhaust to take it from."
	out[#out + 1] = "[HEAT]"
	out[#out + 1] = "CHARGE_K=0"
	out[#out + 1] = "TORQUE_PERC=0"

	return JoinLines(out)
end


--THE CONTROLLER THE ERS SECTION NAMES. `DEFAULT_CONTROLLER=0` points at `ctrl_ers_0.ini`, and a
--file that is named but missing is the kind of thing that turns a working car into one that will
--not load. It is written even though delivery is zero, so nothing dangles.
function CACExporter.BuildElectricErsController()
	return JoinLines({
		"; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION,
		"; Named by ers.ini's DEFAULT_CONTROLLER. Delivery is zero by design - see",
		"; kers_torque.lut - so this exists to be found rather than to do anything.",
		"",
		"[HEADER]",
		"NAME=Regen",
		"",
		"[CONTROLLER_0]",
		"COMBINATOR=ADD",
		"INPUT=GAS",
		"LUT=kers_gas.lut",
		"FILTER=0.96",
		"UP_LIMIT=1",
		"DOWN_LIMIT=0",
	})
end


function CACExporter.BuildElectricErsGasLut()
	return JoinLines({ "0|0", "1|0" })
end


--TAKES THE DRIVETRAIN EFFICIENCY, like every other car's power curve does.
--
--The first version did not, and it showed up as a car that got to speed too easily. `power.lut`
--carries torque AT THE WHEELS - `BuildPowerLut` multiplies the combustion curve by the drivetrain
--efficiency for exactly that reason - and the electric path skipped it, handing the motor's full
--crank output straight to the road. About ten per cent of free power that no other car gets.
--
--Measured against the car it was found on: with losses the top speed comes out at 217.9 km/h and
--Automation says 218; without them, 226.2. **Automation's own figure already assumes the losses**,
--so skipping them did not merely add power, it broke agreement with the number on the car page.
--
--A motor through a single reduction really does lose less than an engine through a gearbox, but
--Automation models the gearbox it was given and that is the only figure there is - and it is far
--closer to the truth than 1.0.
function CACExporter.BuildElectricPowerLut(motor, efficiency)
	if type(motor) ~= "table" then
		return nil
	end

	--0.88, THE SAME GUESS DrivetrainEfficiency MAKES, not 1. This is unreachable today -
	--both callers pass that function's return, which is already range-checked - but it
	--used to say `efficiency = 1`, and a silent 1 here is a car handed the full crank
	--curve at the wheels. That is the exact failure this whole path exists to prevent, so
	--the last line of defence should not be the one that reintroduces it.
	if not IsNumber(efficiency) or efficiency <= 0.4 or efficiency > 1 then
		efficiency = 0.88
	end

	local points = CACExporter.ElectricMotorPoints(motor)
	local out = {}

	for i = 1, #points do
		out[#out + 1] = string.format("%.0f|%.1f", points[i][1], points[i][2] * efficiency)
	end

	return JoinLines(out)
end


function CACExporter.BuildEngineIni(CarCalculator)
	local CarInfo = Sub(CarCalculator, "CarInfo")
	local TrimInfo = Sub(CarInfo, "TrimInfo")
	local ModelInfo = Sub(Sub(TrimInfo, "EngineInfo"), "ModelInfo")
	local Results = Sub(ModelInfo, "Results")
	local curves = Sub(Results, "UE4Curves")

	if type(Results) ~= "table" then
		return nil, nil
	end

	--THE ELECTRIC PATH RETURNS EARLY AND SHARES NOTHING BELOW. A motor has no turbo to unwind,
	--no boost to divide out of the curve, and no idle to protect, so every line under here is
	--about a machine this car does not have. Kept as a separate exit rather than a set of
	--`if not electric` guards threaded through 250 lines of combustion code.
	if CarIsElectric(CarCalculator) then
		local motor = CACExporter.ElectricMotor(Results)

		if type(motor) == "table" then
			local out = {}

			out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
			out[#out + 1] = "; ELECTRIC. `!ev!` or `!ev2!` in this car's Automation description."
			out[#out + 1] = "; `!ev!` is the marker Automation's own BeamNG exporter reads; the two"
			out[#out + 1] = "; differ only in gearing, which is settled in drivetrain.ini."
			out[#out + 1] = ";"
			out[#out + 1] = string.format(
				"; Automation modelled a %.0f rpm combustion engine making %.0f kW. That peak",
				motor.redline, motor.peakPowerKw)
			out[#out + 1] = string.format(
				"; power is preserved and re-shaped onto a motor curve: %.0f Nm peak, %.0f rpm",
				motor.peakTorque, motor.maxRpm)
			out[#out + 1] = string.format(
				"; ceiling, peak power at %.0f rpm.", motor.powerRpm)
			out[#out + 1] = "; The curve shape is measured from the one readable electric car in"
			out[#out + 1] = "; the installed library, not invented."
			out[#out + 1] = ""
			out[#out + 1] = "[HEADER]"
			out[#out + 1] = "VERSION=1"
			out[#out + 1] = "POWER_CURVE=power.lut"
			out[#out + 1] = "COAST_CURVE=FROM_COAST_REF"
			out[#out + 1] = ""
			out[#out + 1] = "[ENGINE_DATA]"
			out[#out + 1] = "; A motor does not breathe, so thin air costs it nothing."
			out[#out + 1] = "ALTITUDE_SENSITIVITY=0"
			out[#out + 1] = "; One rotor, not a crank and flywheel and clutch. This is what"
			out[#out + 1] = "; every gear change has to speed up or slow down, so it is also"
			out[#out + 1] = "; what decides whether a shift marks the road."
			out[#out + 1] = string.format("INERTIA=%.4f", ElectricInertia(motor))
			out[#out + 1] = string.format("LIMITER=%.0f", motor.maxRpm)
			out[#out + 1] = "LIMITER_HZ=30"
			out[#out + 1] = "; An electric car has no idle and cannot stall. AC still needs a"
			out[#out + 1] = "; floor, so this is only low enough to never be in the way."
			out[#out + 1] = string.format("MINIMUM=%.0f", ELECTRIC_MINIMUM_RPM)
			out[#out + 1] = ""
			out[#out + 1] = "; REGENERATIVE BRAKING, which is what engine braking means on an"
			out[#out + 1] = "; electric car - and why it is far stronger than a piston engine's."
			out[#out + 1] = string.format(
				"; %.0f%% of peak torque, the figure measured off the electric car in the",
				ELECTRIC_REGEN_FRACTION * 100)
			out[#out + 1] = string.format(
				"; library, bounded so it never brakes harder than %.1fx the motor's own power.",
				ELECTRIC_REGEN_POWER_LIMIT)
			out[#out + 1] = "[COAST_REF]"
			out[#out + 1] = string.format("RPM=%.0f", motor.maxRpm)
			out[#out + 1] = string.format("TORQUE=%.0f", ElectricRegenTorque(motor))
			out[#out + 1] = "NON_LINEARITY=0"
			out[#out + 1] = ""
			out[#out + 1] = "[DAMAGE]"
			out[#out + 1] = "TURBO_BOOST_THRESHOLD=1000"
			out[#out + 1] = "TURBO_DAMAGE_K=0"
			out[#out + 1] = string.format("RPM_THRESHOLD=%.0f", motor.maxRpm * 1.5)
			out[#out + 1] = "RPM_DAMAGE_K=1"

			--The same figure a petrol car would get: Automation models the gearbox it was
			--given, and the motor still turns through it.
			local evEfficiency, evNote = CACExporter.DrivetrainEfficiency(CarCalculator)

			return JoinLines(out), CACExporter.BuildElectricPowerLut(motor, evEfficiency),
				string.format("%.4f (%s) - applied to the motor curve", evEfficiency,
					tostring(evNote)),
				"no turbo - electric",
				string.format("%.0f Nm regen at %.0f rpm",
					ElectricRegenTorque(motor), motor.maxRpm)
		end
	end

	local limiter = NumberOr(Sub(Results, "MaxRPM"), 7000)

	-- IdleSpeed is where the curve actually starts. Results.Idle is a floor constant
	-- and is often far below the first curve sample, which makes AC stall the car.
	local idle = NumberOr(Sub(Results, "IdleSpeed"), 1000)

	--The turbo, before anything is written: the power curve has to be divided by it and the
	--[TURBO_0] section has to be built from it, and both want the same answer.
	local rpmAxis = Sub(curves, "RPM")
	local boost, boostNote = nil, "no rpm axis"
	local fit = nil

	if type(rpmAxis) == "table" and #rpmAxis > 1 then
		boost, boostNote = CACExporter.BoostCurve(CarCalculator, rpmAxis)

		if type(boost) == "table" then
			fit = CACExporter.FitTurbo(boost, rpmAxis)
		end
	end

	local inertia = CACExporter.EngineInertia(Results)
	local coastRPM, coastTorque, coastNote = CACExporter.BuildCoastReference(curves, limiter)

	coastRPM = NumberOr(coastRPM, limiter)
	coastTorque = NumberOr(coastTorque, 20)

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Engine: " .. tostring(Sub(ModelInfo, "Name"))
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=1"
	out[#out + 1] = "POWER_CURVE=power.lut"
	out[#out + 1] = "COAST_CURVE=FROM_COAST_REF"
	out[#out + 1] = ""
	out[#out + 1] = "[ENGINE_DATA]"
	out[#out + 1] = "ALTITUDE_SENSITIVITY=0.1"
	out[#out + 1] = string.format("INERTIA=%.4f", inertia)
	out[#out + 1] = string.format("LIMITER=%.0f", limiter)
	out[#out + 1] = "LIMITER_HZ=30"
	out[#out + 1] = string.format("MINIMUM=%.0f", idle)

	if fit ~= nil then
		--WHERE THE COCKPIT TURBO KNOB STARTS, 0-1. Without this line the knob starts at ZERO
		--and the car arrives making no boost, which on a de-boosted power curve is about half
		--power. See COCKPIT_ADJUSTABLE below for how long that cost us.
		out[#out + 1] = "DEFAULT_TURBO_ADJUSTMENT=1"
	end

	out[#out + 1] = ""
	out[#out + 1] = "[COAST_REF]"
	out[#out + 1] = string.format("RPM=%.0f", coastRPM)
	out[#out + 1] = string.format("TORQUE=%.2f", coastTorque)
	out[#out + 1] = "NON_LINEARITY=0"
	out[#out + 1] = ""
	--Both of these are dead as far as the physics goes - COAST_CURVE above is set to
	--FROM_COAST_REF, so the reference point is what AC actually uses. They are written
	--anyway because the Kunos template carries them with the note "OBSOLETE SECTION. Must
	--copy to keep AC from crashing, but do not use for data", and two empty sections are
	--a cheap insurance premium.
	out[#out + 1] = "[COAST_DATA]"
	out[#out + 1] = "COAST0=0"
	out[#out + 1] = "COAST1=0"
	out[#out + 1] = "COAST=0"
	out[#out + 1] = ""
	out[#out + 1] = "[COAST_CURVE]"
	out[#out + 1] = "COAST=0"
	out[#out + 1] = ""

	--THE TURBO. Absent entirely on a naturally aspirated car, which is what AC expects -
	--every key below appears in all 26 turbocharged cars checked with readable data, so
	--writing a partial section would be worse than writing none.
	if fit ~= nil then
		out[#out + 1] = "[TURBO_0]"

		--MAX_BOOST is the ceiling AC will never exceed and WASTEGATE is where it is held.
		--Both are the measured plateau: the wastegate IS what produced that plateau, so
		--there is nothing above it to allow for.
		out[#out + 1] = string.format("MAX_BOOST=%.4f", fit.peak)
		out[#out + 1] = string.format("WASTEGATE=%.4f", fit.peak)
		out[#out + 1] = string.format("DISPLAY_MAX_BOOST=%.4f", fit.peak)
		out[#out + 1] = string.format("REFERENCE_RPM=%.0f", fit.refRpm)
		out[#out + 1] = string.format("GAMMA=%.3f", fit.gamma)

		--WHAT THE CLAMP COSTS, as a comment so AC never reads it. Only written when the fit
		--actually hit the ceiling; a car whose curve fits inside the range has nothing to say.
		if fit.clamped then
			out[#out + 1] = string.format(
				"; the curve wants GAMMA=%.2f at REFERENCE_RPM=%.0f, held back to %.2f by the"
				.. " 1-5 convention", fit.freeGamma, fit.freeRefRpm, fit.gamma)
			out[#out + 1] = string.format(
				"; fitting error against Automation's own boost curve: %.4f bar as written,"
				.. " %.4f bar unclamped", fit.miss, fit.freeMiss)
		end

		--LAG IS THE ONE THING AUTOMATION DOES NOT MODEL. There is no turbine size, no
		--inertia, nothing in the API that says how fast this spools - so these come from the
		--stock fleet rather than from anything derived. Said plainly because it is the only
		--number here that is a convention instead of a measurement.
		--
		--BUT IT MUST DEPEND ON WHAT IS DRIVING IT. AC has no supercharger model, so a blower
		--is written as a turbo like everything else - and giving it the turbo's lag made the
		--first supercharged car build boost over about two thirds of a second. A belt-driven
		--charger cannot lag: it is geared to the crank, so boost arrives with the revs.
		--
		--AC moves boost toward its target once per physics step, so a value nearer 1 is
		--SLOWER. At 333 Hz, 0.9955 is roughly a 0.7 s response and 0.95 about 60 ms.
		--
		--THE SUPERCHARGER FIGURE IS DERIVED, NOT COPIED, and the reason is worth recording:
		--there is no reference car to copy it from. Kunos ships its cars PACKED - 210 of the
		--228 unauthored cars in the library have a data.acd and no readable engine.ini - so
		--every "fleet" figure in this exporter, the turbo lag below included, comes from mods
		--rather than from Kunos. Two supercharged mods disagree flatly on lag (0.982 and
		--0.997, a four-fold difference) so there is no consensus to follow either.
		--
		--What they DO agree on is the shape: both write GAMMA=1 with REFERENCE_RPM at 1500
		--and 1200, which is the flat curve the fit above now finds on its own.
		--
		--So lag is taken from what a belt drive physically does instead. A supercharger is
		--geared to the crank: there is no turbine to spin up, and the only real delay is the
		--manifold filling, which is tens of milliseconds. 0.95 is 60 ms, and slightly slower
		--coming down as the manifold bleeds off.
		--
		--Twincharged takes the supercharger's, because the blower is what answers first and
		--the turbo is behind it.
		local charger, chargerWhy, chargerName = CACExporter.ChargerKind(ModelInfo)

		--AND NOT EVERY TURBO IS THE SAME EITHER. Automation says which bearing it runs on and
		--whether it is variable geometry, and both change spool more than anything else about
		--a turbo does:
		--
		--  ball bearing  far less friction at the shaft, so it comes up appreciably sooner.
		--                This is the single biggest reason two turbos of the same size feel
		--                different, and it was being ignored.
		--  VGT           the vanes close down to keep the turbine loaded at low flow, which
		--                is the whole point of them - so there is very little lag to model.
		--
		--The journal figure is the fleet median and stays the reference; the others are moved
		--from it by how much less shaft friction or turbine stall each one has. All three are
		--conventions, as the note above says.
		local turbo1 = Sub(Sub(ModelInfo, "Results"), "Turbo_1")
		local bearing = tostring(Sub(Sub(ModelInfo, "AspirationItemSubOption_1"),
			"BearingType") or ""):lower()

		if charger == "supercharger" or charger == "twincharged" then
			out[#out + 1] = "LAG_UP=0.95"
			out[#out + 1] = "LAG_DN=0.97"
		elseif Sub(turbo1, "IsVGT") == true then
			out[#out + 1] = "LAG_UP=0.988"
			out[#out + 1] = "LAG_DN=0.991"
		else
			--BEARING FIRST, THEN THE HOUSING. Both change spool and they are independent
			--choices in Automation, so a twin-scroll on ball bearings should be quicker than
			--either alone rather than getting whichever branch happened to be tested first.
			local lagUp, lagDn = 0.9955, 0.994

			if string.find(bearing, "ball", 1, true) ~= nil then
				lagUp, lagDn = 0.9925, 0.9925
			end

			--A TWIN SCROLL exists to spool sooner: the exhaust pulses are kept separate so
			--they arrive at the turbine without interfering, which keeps it loaded at low
			--flow. That is the entire reason to fit one, and it was being ignored - the first
			--one exported got the same lag as a plain single-scroll.
			--
			--A convention like the rest of this block, and a deliberately small one, because
			--nothing measures how much sooner.
			if string.find(tostring(chargerName or ""), "Twin_Scroll", 1, true) ~= nil then
				lagUp = lagUp - 0.0015
				lagDn = lagDn - 0.0010
			end

			out[#out + 1] = string.format("LAG_UP=%.4f", lagUp)
			out[#out + 1] = string.format("LAG_DN=%.4f", lagDn)
		end
		--ADJUSTABLE BOOST: ON. The knob plus a default, and it needs BOTH.
		--
		--COCKPIT_ADJUSTABLE=1 on its own starts the car at ZERO BOOST. That is real and it was
		--measured twice: with the flag on and the saved setup deleted, AC wrote [TURBO] VALUE=0
		--and the car made no boost. On a de-boosted power curve that is roughly half power.
		--
		--The missing half is DEFAULT_TURBO_ADJUSTMENT in [ENGINE_DATA] above - a 0-1 fraction,
		--and NOT anything in setup.ini, which is where two earlier attempts went looking because
		--the knob shows up on the setup screen. It sets the starting position exactly: of the
		--nine cars in the library with an adjustable turbo, eight carry it, and the one that does
		--not (lm_volvo_amazon) is precisely the car that would arrive at zero. Its value predicts
		--the saved setup value, x10, on every car that has been driven:
		--
		--    lotus_98t (Kunos)   0.6  -> [TURBO] VALUE=6
		--    formula_ds          0.8  -> VALUE=8
		--    esda_thunnawat_s15  1.00 -> VALUE=10
		--
		--We write 1. The power curve is de-boosted on the assumption of full boost, so any lower
		--default would have the car under-report against its own Automation figures.
		--
		--TO TEST ANY OF THIS, DELETE THE CAR'S SAVED SETUP FIRST. last.ini carries the turbo
		--value and AC restores it over the default, so a car once driven at 0 stays at 0 no
		--matter what is exported afterwards.
		out[#out + 1] = "COCKPIT_ADJUSTABLE=1"
		out[#out + 1] = ""
	end

	out[#out + 1] = "[DAMAGE]"
	out[#out + 1] = string.format("RPM_THRESHOLD=%.0f", limiter + 200)
	out[#out + 1] = "RPM_DAMAGE_K=1"

	--Written only alongside a turbo, and set clear of what this engine actually makes. A
	--missing threshold is safe - 5 of 26 stock turbo cars omit it - but a threshold BELOW
	--the car's own boost would have it eating itself at full throttle.
	if fit ~= nil then
		out[#out + 1] = string.format("TURBO_BOOST_THRESHOLD=%.4f", fit.peak + 0.5)
		out[#out + 1] = "TURBO_DAMAGE_K=5"
	end

	local efficiency, note = CACExporter.DrivetrainEfficiency(CarCalculator)

	--Handed back for the report rather than written into Data here: Data is a local of the
	--export function further down and is not in scope at this point
	local turboNote = "naturally aspirated"

	if fit ~= nil then
		turboNote = string.format(
			"boost %.3f peak, full by %.0f rpm, gamma %.2f; curve divided by it (%s)",
			fit.peak, fit.refRpm, fit.gamma, tostring(boostNote))
	elseif type(boostNote) == "string" then
		turboNote = "no turbo: " .. boostNote
	end

	--Reported whether or not anything went wrong with it. The last-sample read this
	--replaced was wrong on over half the fleet and nothing said so - the slope only came to
	--light from a car that revved itself to death. A number this easy to get wrong should
	--be visible on every export, not just the broken ones.
	local coastReport = string.format("%.1f Nm per 1000 rpm (%.2f Nm at %.0f)",
		coastTorque / coastRPM * 1000, coastTorque, coastRPM)

	if type(coastNote) == "string" then
		coastReport = coastReport .. " - CLAMPED, " .. coastNote
	end

	return JoinLines(out), CACExporter.BuildPowerLut(curves, efficiency, fit),
		string.format("%.4f (%s)", efficiency, tostring(note)), turboNote, coastReport
end


------------------------------------------------------------------------------------
-- drivetrain.ini
------------------------------------------------------------------------------------

-- Automation names a differential type; AC wants three numbers. This table is a
-- MODELLING CHOICE, not exported data - Automation has no lock coefficients to give.
-- POWER and COAST are lock ratios 0-1 under load and on overrun, PRELOAD is in Nm.
--**THE OPEN DIFFERENTIAL IS CALLED `Diff_Standard_Name`, NOT `Diff_Open_Name`.**
--
--`Diff_Open_Name` was invented and has never matched a car. An unmatched name falls through to
--the GEARED LSD default below, so every open-diff road car was quietly exported with a 45 per
--cent power lock - five of the fourteen cars exported here. Nothing looked wrong because every
--row in this table is plausible; the car simply had more traction out of a corner than it should.
--
--CONFIRMED BY ELIMINATION, and the elimination is now complete. Automation's UI lists seven
--differentials and all seven keys have been seen across the exported fleet:
--
--    Open              Diff_Standard_Name         <- this row
--    Manual Locker     Diff_Locker_Name
--    Clutched LSD      Diff_ClutchedLSD_Name
--    Clutched Race LSD Diff_ClutchedRaceLSD_Name
--    Helical LSD       Diff_GearedLSD_Name        (a helical IS a geared LSD)
--    Viscous LSD       Diff_ViscLSD_Name
--    Electric LSD      Diff_ElecLSD_Name
--
--Every other UI entry is named for its mechanism and accounted for, so Standard is the plain one.
--Its `Description` is only `Diff_Standard_Desc` - differentials carry no plain-English `Tutorial`
--the way `FuelSystemType` does, so elimination was the only route.
--
--`Diff_Open_Name` IS KEPT as an alias rather than deleted: it costs one line, and if some
--Automation build does use it the alternative is silently falling back to a geared LSD again.
local DIFF_SETTINGS = {
	Diff_Standard_Name       = { power = 0.00, coast = 0.00, preload = 0 },
	Diff_Open_Name           = { power = 0.00, coast = 0.00, preload = 0 },
	Diff_ViscLSD_Name        = { power = 0.25, coast = 0.15, preload = 20 },
	Diff_GearedLSD_Name      = { power = 0.45, coast = 0.25, preload = 30 },
	Diff_ClutchedLSD_Name    = { power = 0.55, coast = 0.35, preload = 40 },
	Diff_ClutchedRaceLSD_Name = { power = 0.70, coast = 0.50, preload = 60 },
	Diff_ElecLSD_Name        = { power = 0.50, coast = 0.20, preload = 30 },
	Diff_Locker_Name         = { power = 1.00, coast = 1.00, preload = 100 }
}

--THE DIFFERENTIAL FOR A NAME, with ONE fallback that drivetrain.ini and setup.ini both use.
--
--An unrecognised name used to become a GEARED LSD in drivetrain.ini - the same fallback that
--once gave five of fourteen open-diff cars a 45 per cent lock nobody asked for. All seven names
--Automation uses are mapped above, so it cannot fire today; the Automation update that adds an
--eighth is when it would. And setup.ini did its OWN lookup with no fallback, so that car would
--have carried a 45 per cent lock with no slider to take it off again.
--
--OPEN is the conservative answer, because it invents no lock. The second return says the name
--was not recognised, so drivetrain.ini can say so instead of quietly guessing.
local function DiffSettingsFor(name)
	local diff = DIFF_SETTINGS[tostring(name)]

	if diff ~= nil then
		return diff, true
	end

	return DIFF_SETTINGS.Diff_Standard_Name, false
end


-- Automation's CENTRE differential, which has its own short vocabulary rather than the
-- Diff_*_Name one above. Its Drive Type list is RWD, FWD, 4x4, Viscous AWD, Helical AWD,
-- On-Demand AWD and Advanced AWD - four centre differentials and a locked transfer case, and
-- they are the SAME four mechanisms as the axle differentials above minus the two racing ones.
-- That is what settles the numbers: a viscous centre coupling is a viscous LSD sitting between
-- the axles, so it takes the viscous LSD's own figures rather than a second set invented for
-- it. Only the locked case has no axle counterpart, and it takes the locker's.
--
--   4X4        a locked transfer case. Both axles turn together whatever the grip, which is
--              what an off-roader wants and what makes a car with mismatched tyre sizes bind.
--   VISCOUS    a viscous coupling - the only value yet SEEN in a dump, on the 180STR.
--   HELICAL    a torque-biasing gear differential.
--   ON-DEMAND  a clutch pack that drives the second axle once the first slips.
--   ADVANCED   electronically managed.
--
-- MATCHED LOOSELY ON PURPOSE. Only "VISCOUS" has been read off a real car; the rest are the UI's
-- names and Automation's exact spelling of them is not known, so each is found by a fragment its
-- name must contain however it is punctuated. That is also why the old table missed: it held
-- 4X4, CLUTCH and ADVANCED, and the one real value fell straight through it.
--
-- Anything still unrecognised falls through to the car's own differential setting rather than to
-- an invented one, exactly as before.
local CENTRE_DIFFS = {
	{ match = "4X4",    diff = "Diff_Locker_Name" },
	{ match = "LOCK",   diff = "Diff_Locker_Name" },
	{ match = "VISC",   diff = "Diff_ViscLSD_Name" },
	{ match = "HELIC",  diff = "Diff_GearedLSD_Name" },
	{ match = "GEARED", diff = "Diff_GearedLSD_Name" },
	{ match = "DEMAND", diff = "Diff_ClutchedLSD_Name" },
	{ match = "CLUTCH", diff = "Diff_ClutchedLSD_Name" },
	{ match = "ADVANC", diff = "Diff_ElecLSD_Name" },
	{ match = "ELEC",   diff = "Diff_ElecLSD_Name" }
}


--WHICH WHEELS ARE DRIVEN, ASKED TWO WAYS, BECAUSE ONE OF THEM GOES QUIET ON A 4x4.
--
--`DriveType.DrivenWheels` is the obvious field and reads REAR, FRONT or ALL - except on a locked
--4x4, where it says none of those. Reported 2026-09-17: a tester found the PS Lyft Executive
--"feels like 2wd", and it was, because that test fell through to its own default and wrote
--TYPE=RWD on a car whose save file says `DriveType_FLong4x4_Name`. Of the drive types seen here
--only that one misses; FLongAWD_Advanced and FTransAWD_Viscous both answer ALL.
--
--So the drive type's OWN NAME is the second opinion, and it carries more than the field does -
--`FLong4x4`, `FTransAWD_Viscous`, `FLongAWD_Advanced` name the layout, the drive AND the centre
--differential in one string. It is read only where the field did not answer, so nothing that
--works today can be changed by it.
--
--THE NAME TURNED OUT NOT TO BE THERE EITHER. Reported again 2026-10-24: the Lyft re-exported
--TYPE=RWD with this fallback in place. Its save file says DriveType_FLong4x4_Name, but no such
--string appears anywhere in its dump - `DriveType.Name` was only ever read from a stand-in in the
--test, never from the game. What the game DOES carry: a CENTRE DIFFERENTIAL, on DriveType itself
--(the drivetrain efficiency code has long tested `CenterDiff == "4X4"`) and in GetCarParameters,
--whose fields an old probe printed off the 180STR as `CenterDiff=VISCOUS  DrivenWheels=ALL`. A
--car with a centre differential drives all four wheels by definition, so a centre diff this
--exporter recognises now decides it whenever neither DrivenWheels does. CarCalculator is optional;
--without it only the gearbox's own fields are read, as before.
function DriveTypeOf(GearboxInfo, CarCalculator)
	local driveType = Sub(GearboxInfo, "DriveType")
	local params = nil

	if CarCalculator ~= nil then
		params = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	end

	local function Names(value)
		return value == "ALL" or value == "FRONT" or value == "REAR"
	end

	local driven = Sub(driveType, "DrivenWheels")

	if not Names(driven) and Names(Sub(params, "DrivenWheels")) then
		driven = Sub(params, "DrivenWheels")
	end

	--The table's name if it has one, and the value itself if the whole thing is a string
	local named = Sub(driveType, "Name")

	if named == nil and type(driveType) == "string" then
		named = driveType
	end

	local bare = string.gsub(string.upper(tostring(named)), "[^A-Z0-9]", "")

	--The centre differential, from the drive type and failing that from the car's parameters
	local centreField = Sub(driveType, "CenterDiff")

	if CentreDiffFor(centreField) == nil and CentreDiffFor(Sub(params, "CenterDiff")) ~= nil then
		centreField = Sub(params, "CenterDiff")
	end

	local traction = nil

	--A LOCKED CENTRE OVERRIDES A NAMED AXLE. Seen on the Lyft's export of 2026-10-24, the first
	--dump to print DriveType at all: `CenterDiff 4X4` with `DrivenWheels REAR`. On a locked 4x4
	--Automation names the PRIMARY axle - rear, for a front-engined longitudinal layout - and the
	--transfer case is what drives the front. The September note claimed the field said nothing on
	--a 4x4; it says REAR, and trusting it is how this car shipped rear drive three times. Only the
	--locked centre does this: no viscous, helical or other centre has been seen beside a named
	--axle, so those still defer to the field.
	local _, lockedCentre = CentreDiffFor(centreField)

	if driven == "ALL" then
		traction = "AWD"
	elseif (driven == "REAR" or driven == "FRONT") and lockedCentre then
		traction = "AWD"
	elseif driven == "FRONT" then
		traction = "FWD"
	elseif driven == "REAR" then
		traction = "RWD"
	elseif CentreDiffFor(centreField) ~= nil then
		traction = "AWD"
	elseif string.find(bare, "4X4", 1, true) or string.find(bare, "AWD", 1, true) then
		traction = "AWD"
	elseif string.find(bare, "FWD", 1, true) then
		traction = "FWD"
	else
		traction = "RWD"
	end

	--The centre differential, named in its own field where there is one and in the drive type's
	--name otherwise - `FLong4x4` is a locked transfer case and says so.
	local centreName = centreField

	if CentreDiffFor(centreName) == nil then
		centreName = named
	end

	return traction, centreName, tostring(named), driven ~= nil
end


--The centre differential for Automation's name for it, and whether it is a LOCKED one. Case and
--punctuation are stripped first, so ON_DEMAND, On-Demand and ONDEMAND are one answer.
function CentreDiffFor(name)
	local bare = string.gsub(string.upper(tostring(name)), "[^A-Z0-9]", "")

	if bare == "" or bare == "NONE" or bare == "NIL" then
		return nil, false
	end

	for i = 1, #CENTRE_DIFFS do
		local entry = CENTRE_DIFFS[i]

		if string.find(bare, entry.match, 1, true) ~= nil then
			return DIFF_SETTINGS[entry.diff], entry.diff == "Diff_Locker_Name"
		end
	end

	return nil, false
end


--HOW MUCH OF THE TORQUE GOES TO THE FRONT AXLE, from Automation rather than from a guess.
--
--`Gearbox.PowerDistribution` is the front share as a fraction, and the exported fleet says so
--without ambiguity: 0 on all 24 rear-drive cars, 1 on all 4 front-drive ones, and 0.45 on the
--only four-wheel-drive one. This file used to state that the split "is NOT in Automation's data
--anywhere" and write a fixed 40 - four points off a figure that was in the dump the whole time,
--three lines above the DriveType it did read.
--
--The fallbacks stay for a car whose dump predates the field, or whose value cannot be a split at
--all: even for a locked transfer case, since locking is what makes it even, and 40 otherwise,
--which sits between the library's 34 and 50.
function FrontShareOf(GearboxInfo, locked)
	local share = Sub(GearboxInfo, "PowerDistribution")

	--0 and 1 are the pure two-wheel-drive answers, so on a four-wheel-drive car they mean the
	--field is not describing this car's split and the fallback is the honest reading.
	if type(share) == "number" and share > 0.001 and share < 0.999 then
		return share * 100, true
	end

	return (locked and 50 or 40), false
end


--WHICH OF AUTOMATION'S SEVEN GEARBOXES THIS IS.
--
--**"AutoManual" CONTAINS BOTH "Auto" AND "Manual", AND THAT WAS A REAL BUG.** Two independent
--substring tests were being run - `Manual` for the gearstick and `Auto` for the torque converter -
--so an automated manual came out as BOTH: an H-pattern shifter with a clutch pedal and autoblip,
--AND a 500 ms slurred automatic shift. That car does not exist. An AMT is a single clutch worked
--by the gearbox: paddles, no pedal, and a fast jerky change, which is nearly the opposite of a
--torque converter.
--
--ORDER IS THE WHOLE THING HERE. Every test below would match something later in the list, so the
--specific names have to be asked first and the bare words last. That is exactly what two separate
--`string.find` calls could not express, which is why this is one function returning one answer.
--
--SEEN IN DUMPS: `GearboxType_Sequential_Name`, `GearboxType_SequentialDblClutch_Name`. Automation's
--UI lists Manual / Automatic / Adv. Automatic / Auto Manual / Dual Clutch / Sequential /
--Continuous, and note that DUAL CLUTCH arrives as a Sequential variant rather than its own word.
--The rest are inferred from the same convention; anything unmatched falls to sequential, which is
--what AC shows as paddles and is the safe default for a box we cannot name.
function GearboxKindOf(name)
	name = tostring(name)

	local function has(word)
		return string.find(name, word, 1, true) ~= nil
	end

	--Continuously variable, before anything else: it has no discrete ratios at all.
	if has("CVT") or has("Continuous") then
		return "cvt"
	end

	--Two clutches, so it changes without interrupting drive. Must precede "Sequential",
	--which its own name contains.
	if has("DblClutch") or has("DualClutch") then
		return "dualclutch"
	end

	--BEFORE both "Auto" and "Manual", because it contains both.
	if has("AutoManual") then
		return "automanual"
	end

	if has("Sequential") then
		return "sequential"
	end

	if has("Auto") then
		return "automatic"
	end

	if has("Manual") then
		return "manual"
	end

	return "sequential"
end


--THE HONEST VERSION OF "TOP SPEED IS UNCHANGED", written into both electric gearings.
function ElectricCeilingNote(out, motor)
	local fraction = ElectricCeilingPowerFraction(motor)

	if not IsNumber(fraction) then
		return
	end

	out[#out + 1] = string.format(
		";   this motor makes %.0f%% of its peak power at the ceiling.", 100 * fraction)

	--Two thirds is the line between a motor that can pull its own gearing and one that cannot.
	--Below it the car runs out well short of the ceiling and the gear is taller than it is worth.
	if fraction < 0.66 then
		out[#out + 1] = "; SO THE REAL TOP SPEED IS LOWER THAN THE COMBUSTION CAR'S. The gear is"
		out[#out + 1] = "; sized by rpm, not by power, and this motor has little left up there -"
		out[#out + 1] = "; expect it to run out some way below the ceiling and sit at that speed."
	end
end


--THE GEARING drivetrain.ini ACTUALLY WROTE, for setup.ini's gear sliders. Filled in by
--BuildDrivetrainIni and read by BuildSetupIni, which runs after it - the same arrangement as
--ROD_LENGTH_METRES, so the sliders are built around the ratios the car really has, CVT expansion
--and electric replacement included. Emptied at the top of each drivetrain build so a car whose
--gearbox could not be read cannot inherit the previous car's.
GEARING = { ratios = nil, final = nil, cvt = false }

--SHIFT RULES SHARED BY THE PLAYER'S AUTO-SHIFTER AND THE AI, so the two cannot drift apart.
--
--They had. drivetrain.ini gave a manual gearbox a 0.19 s throttle cut and ai.ini gave the AI
--0.30 s on the same car, and an electric car's AI shifted at the redline of the petrol engine
--the car does not have. One definition each now, used by both files.

--The auto-shifter goes up just under the limiter.
local AUTO_SHIFT_UP_FRACTION = 0.97

--The auto-shifter comes down at this fraction of the engine's PEAK-TORQUE rpm, so the engine
--lands back on its torque curve rather than below it.
local AUTO_SHIFT_DOWN_OF_TORQUE_RPM = 0.65

--AN ELECTRIC MOTOR HAS NO PEAK-TORQUE RPM to measure the down point from - it makes its torque
--from standstill - so 54% of its ceiling stands in for one. The downshift therefore lands at
--0.54 x 0.65 = 35% of the ceiling, well under half, while an upshift at 97% drops the motor to
--0.97 / ELECTRIC_GEAR_STEP (1.7) = 57%. A wide gap on purpose: anything nearer and the
--two-speed box hunts between its gears. Coming down from 35% puts first gear at 60%.
local ELECTRIC_TORQUE_RPM_FRACTION = 0.54

--HOW LONG THE THROTTLE IS CUT FOR A GEAR CHANGE. Measured across the 94 mods that set it: median
--0.19, which is what anything with a clutch or a dog box gets. A true automatic is slower, 0.30,
--the one part of a torque converter AC can represent. A CVT never interrupts drive, so its cut
--matches its own 30 ms step - at 0.30 s a step it spent about four seconds of a full-range pull
--with the throttle shut.
--
--Keyed off GearboxKindOf, so a CVT is recognised by either of the names it can carry. The
--drivetrain file used to test for "CVT" alone here, which would have given one named
--"Continuous" the 0.30 s automatic cut.
local function GasCutoffTime(gearboxName)
	local kind = GearboxKindOf(gearboxName)

	if kind == "cvt" then
		return 0.03
	elseif kind == "automatic" then
		return 0.30
	end

	return 0.19
end


function CACExporter.BuildDrivetrainIni(CarCalculator)
	GEARING = { ratios = nil, final = nil, cvt = false }

	local CarInfo = Sub(CarCalculator, "CarInfo")
	local TrimInfo = Sub(CarInfo, "TrimInfo")
	local GearboxInfo = Sub(TrimInfo, "Gearbox")
	local TrimResults = Sub(TrimInfo, "Results")

	if type(GearboxInfo) ~= "table" then
		return nil
	end

	--The drive type's own name is the second opinion where DrivenWheels does not answer, which
	--is what a locked 4x4 does - see DriveTypeOf.
	local tractionType, centreDiffName, driveTypeName, drivenKnown = DriveTypeOf(GearboxInfo, CarCalculator)

	local ratios, realDiffRatio = SafeCall(CarCalculator.GetRealGearRatios, CarCalculator)

	if type(ratios) ~= "table" or #ratios == 0 then
		return nil
	end

	local finalDrive = NumberOr(realDiffRatio, NumberOr(Sub(GearboxInfo, "DiffRatio"), 4.0))

	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

	-- gearDelay is in seconds; AC wants milliseconds
	local shiftMs = NumberOr(Sub(carParameters, "gearDelay"), 0.15) * 1000

	-- Automation sizes the gearbox to a torque limit, which is the honest source for
	-- how much the clutch can hold
	local clutchTorque = NumberOr(Sub(TrimResults, "GearboxTorqueLimit"), 400)

	--Read once here: the ratios and the clutch both need the answer.
	local electricMode = ElectricGearingMode(CarCalculator)
	local isElectric = electricMode ~= nil
	local motor = nil

	if isElectric then
		motor = CACExporter.ElectricMotor(
			Sub(Sub(Sub(TrimInfo, "EngineInfo"), "ModelInfo"), "Results"))

		--AUTOMATION SIZED THE GEARBOX TO THE ENGINE'S TORQUE, and the motor makes more of it at
		--zero rpm than the engine ever did. Left alone the clutch slips permanently and the car
		--will not pull away. Sized to the motor with the same margin, and never reduced.
		--Sized so it can never be the limit. A clutch the driver cannot operate must not be
		--able to slip either, or it becomes an invisible torque limiter on a car whose whole
		--output arrives at once.
		if type(motor) == "table" then
			local needed = motor.peakTorque * 3.0

			if needed > clutchTorque then
				clutchTorque = needed
			end
		end
	end

	local diffName = Sub(Sub(GearboxInfo, "Differential"), "Name")
	local diff, diffKnown = DiffSettingsFor(diffName)

	local losses = NumberOr(Sub(carParameters, "DriveTrainLosses"), 0)

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Gearbox: " .. tostring(Sub(Sub(GearboxInfo, "Type"), "Name"))
	out[#out + 1] = "; Differential: " .. tostring(diffName)

	if not diffKnown then
		out[#out + 1] = "; NOT RECOGNISED - written as an OPEN differential rather than a guessed LSD."
		out[#out + 1] = ";   Add the name to DIFF_SETTINGS in acExporter.lua to give it a lock."
	end

	if losses > 0 then
		out[#out + 1] = string.format("; Automation drivetrain efficiency: %.4f (AC has no field for this;", losses)
		out[#out + 1] = ";   it is already accounted for in the wheel torque AC derives)"
	end

	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=3"
	out[#out + 1] = ""
	out[#out + 1] = "[TRACTION]"
	out[#out + 1] = "TYPE=" .. tractionType
	out[#out + 1] = ""
	--A CVT arrives as a two-number span, so it is expanded before anything is written. Done
	--here rather than where the ratios are read, because the header comment above needs to
	--report what Automation said and this needs to report what AC is being given.
	local isCvt = string.find(tostring(Sub(Sub(GearboxInfo, "Type"), "Name")),
		"CVT", 1, true) ~= nil
	local cvtRatios = nil

	--AN ELECTRIC CAR DOES NOT HAVE THIS GEARBOX. Automation always models one because it always
	--models an engine, so the ratios that arrive here describe a transmission this car does not
	--have and they are thrown away by both markers.
	--
	--WHAT REPLACES THEM is one gear under `!ev!` and two under `!ev2!`, and the tall gear is the
	--same either way - see just below for how it is sized and the note beside
	--ELECTRIC_GEAR_STEP for what the second one buys.
	if isElectric and motor ~= nil and #ratios > 0 then
		local top = ratios[#ratios]

		--THE TALL GEAR IS FIXED BY TOP SPEED, and both markers start here. The motor revs
		--higher than the engine it replaces, so top gear scaled by that ratio reaches the same
		--speed at the ceiling. Everything else about how fast the car goes then follows
		--unchanged, which is the property worth keeping whichever marker was used.
		local tall = top * motor.rpmRatio

		if electricMode == "beamng" then
			--`!ev!` - ONE GEAR, WHICH IS WHAT AN ELECTRIC CAR HAS.
			--
			--Automation always models a gearbox because it always models an engine, so the
			--ratios arriving here describe a transmission this car does not have. A real
			--electric car has a single reduction and no gearbox at all, and six speeds behind a
			--motor is the part that reads as wrong from the driver's seat however well it
			--drives.
			--
			--LAUNCH IS THE PRICE AND IT IS PAID KNOWINGLY. One gear sized to hold top speed
			--cannot also be a first gear; see the note beside the two-speed for why raising the
			--motor's ceiling does not buy a way out of that. It is what makes the flat motor
			--torque necessary, and `!ev2!` is there for when the launch matters more than the
			--gear count.
			out[#out + 1] = string.format(
				"; ELECTRIC (`!ev!`): Automation gave %d gears for an engine this car does not",
				#ratios)
			out[#out + 1] = "; have. Replaced with ONE, because that is what an electric car has."
			out[#out + 1] = string.format(
				"; %.4f is top gear (%.4f) scaled by the motor's higher ceiling (%.0f rpm",
				tall, top, motor.maxRpm)
			out[#out + 1] = string.format(
				"; against the engine's %.0f), so the CEILING falls at the combustion car's top",
				motor.redline)
			out[#out + 1] = "; speed. Whether the car gets there is a separate question:"
			ElectricCeilingNote(out, motor)
			out[#out + 1] = "; One gear cannot launch and reach the top end at once - `!ev2!`"
			out[#out + 1] = "; instead of `!ev!` adds a short first gear for the launch."

			ratios = { tall }
		else
			--`!ev2!` - THE SAME GEAR, WITH A SHORT ONE BELOW IT.
			--
			--With peak power preserved AND top speed preserved, the torque at the wheels is
			--already decided - it is not a tuning choice. Raising the motor's ceiling does not
			--help and it is worth knowing why: peak torque falls as 1/maxRpm while the gear
			--needed to hold top speed rises with maxRpm, so the two cancel exactly. A 20000 rpm
			--motor on this car gives 106 Nm through a 1.509 gear where a 14286 rpm one gives
			--148 Nm through 1.078, and both put the same 3561 N on the road. Reshaping the curve
			--is worth ten per cent and no more. **Only gearing moves it**, and with a single
			--gear the only currency is top speed.
			--
			--So there are two, which is what the fast electric cars actually do rather than a
			--trick to get around AC: a short gear for the launch, a tall one for the top end.
			--First is sized to run out at half the car's top speed, which is where second takes
			--over, and that makes the launch twice as strong with nothing given up at the far
			--end.
			local short = tall * ELECTRIC_GEAR_STEP

			out[#out + 1] = string.format(
				"; ELECTRIC (`!ev2!`): Automation gave %d gears for an engine this car does not",
				#ratios)
			out[#out + 1] = "; have."
			out[#out + 1] = string.format(
				"; Replaced with TWO. Second, %.4f, is top gear (%.4f) scaled by the motor's",
				tall, top)
			out[#out + 1] = string.format(
				"; higher ceiling (%.0f rpm against the engine's %.0f), so the CEILING falls at",
				motor.maxRpm, motor.redline)
			out[#out + 1] = "; the combustion car's top speed. Whether the car gets there:"
			ElectricCeilingNote(out, motor)
			out[#out + 1] = string.format(
				"; First, %.4f, is %.1fx shorter and runs out at half top speed - a single gear",
				short, ELECTRIC_GEAR_STEP)
			out[#out + 1] = "; cannot launch and reach the top end at once, and a two-speed is what"
			out[#out + 1] = "; the quick electric cars use for exactly this reason."
			out[#out + 1] = "; `!ev!` instead of `!ev2!` drops the short gear for a single one."

			ratios = { short, tall }
		end

		--One or two named ratios replace whatever Automation described, a CVT span
		--included, so there is nothing left below for the CVT expansion to act on.
		isCvt = false
	end

	if isCvt then
		cvtRatios = CvtRatios(ratios)

		if cvtRatios ~= nil then
			out[#out + 1] = string.format(
				"; CVT: Automation gives the ratio SPAN %.4f to %.4f, which is not two gears.",
				ratios[1], ratios[#ratios])
			out[#out + 1] = string.format(
				"; Filled with %d geometric steps, shifted almost instantly - the standard way"
				.. " to run a CVT in AC.", CVT_GEARS)
			ratios = cvtRatios
		end
	end

	GEARING.ratios = {}

	for i = 1, #ratios do
		if IsNumber(ratios[i]) then
			GEARING.ratios[#GEARING.ratios + 1] = ratios[i]
		end
	end

	GEARING.final = finalDrive
	GEARING.cvt = cvtRatios ~= nil and isCvt

	out[#out + 1] = "[GEARS]"
	out[#out + 1] = string.format("COUNT=%d", #ratios)

	for i = 1, #ratios do
		if IsNumber(ratios[i]) then
			out[#out + 1] = string.format("GEAR_%d=%.4f", i, ratios[i])
		end
	end

	--Automation models no reverse gear. AC needs one or the car cannot back out of a pit
	--box, so it takes first gear's ratio, which is what a road gearbox roughly does.
	out[#out + 1] = string.format("GEAR_R=%.4f", -NumberOr(ratios[1], 3.0))
	out[#out + 1] = string.format("FINAL=%.4f", finalDrive)
	out[#out + 1] = ""
	out[#out + 1] = "[DIFFERENTIAL]"
	out[#out + 1] = string.format("POWER=%.2f", diff.power)
	out[#out + 1] = string.format("COAST=%.2f", diff.coast)
	out[#out + 1] = string.format("PRELOAD=%.0f", diff.preload)
	out[#out + 1] = ""

	--AC READS A DIFFERENT SECTION ENTIRELY WHEN THE CAR IS AWD.
	--
	--[DIFFERENTIAL] above is only consulted for FWD and RWD. With TYPE=AWD, AC wants [AWD]:
	--a front/rear torque split and THREE differentials, front, centre and rear. We were
	--writing none of it, so every differential figure above was discarded on the only
	--four-wheel-drive car exported so far and AC used its own defaults instead.
	--
	--The centre diff is the one that matters beyond tuning. A car whose axles carry
	--different tyre sizes - a lifted truck with bigger rears, which is exactly the car this
	--was found on - has its wheels turning at different speeds for the same ground speed. A
	--locked centre then forces one axle to slip permanently, which reads as a constant slip
	--ratio and leaves traction control cutting in at any speed. That is a real property of
	--the car rather than a bug to hide, so it is written as Automation describes it.
	--
	--The front and rear diffs both take the car's OWN differential, because Automation
	--models one for the car and inventing a second would be saying more than it does.
	if tractionType == "AWD" then
		local centreName = centreDiffName
		local centre, locked = CentreDiffFor(centreName)
		local known = centre ~= nil

		if centre == nil then
			centre = diff
		end

		local frontShare, measured = FrontShareOf(GearboxInfo, locked)

		out[#out + 1] = "; Drive type: " .. driveTypeName
			.. (drivenKnown and "" or " - Automation named no driven wheels for it, so the"
				.. " drive was read from that name")
		out[#out + 1] = "; Centre differential: " .. tostring(centreName)
			.. (known and "" or " - not a name this exporter knows,"
				.. " so the car's own differential setting is used for it")
		out[#out + 1] = "; Front torque share: " .. (measured
			and "Automation's own Gearbox.PowerDistribution"
			or "not given by this car, so the default for its centre differential")
		out[#out + 1] = "[AWD]"
		out[#out + 1] = string.format("FRONT_SHARE=%.0f", frontShare)
		out[#out + 1] = string.format("FRONT_DIFF_POWER=%.2f", diff.power)
		out[#out + 1] = string.format("FRONT_DIFF_COAST=%.2f", diff.coast)
		out[#out + 1] = string.format("FRONT_DIFF_PRELOAD=%.0f", diff.preload)
		out[#out + 1] = string.format("CENTRE_DIFF_POWER=%.2f", centre.power)
		out[#out + 1] = string.format("CENTRE_DIFF_COAST=%.2f", centre.coast)
		out[#out + 1] = string.format("CENTRE_DIFF_PRELOAD=%.0f", centre.preload)
		out[#out + 1] = string.format("REAR_DIFF_POWER=%.2f", diff.power)
		out[#out + 1] = string.format("REAR_DIFF_COAST=%.2f", diff.coast)
		out[#out + 1] = string.format("REAR_DIFF_PRELOAD=%.0f", diff.preload)
		out[#out + 1] = ""
	end
	--WHICH GEARBOX THIS ACTUALLY IS.
	--
	--Automation has been telling us all along - Gearbox.Type.Name is written into the header
	--of this very file as a comment and was never read back. A manual wants an H-pattern;
	--everything else is sequential, which is what AC shows as paddles.
	--
	--Matched as PLAIN TEXT, not a pattern: these are localisation keys of the form
	--GearboxType_Manual_Name and only the middle word is dependable.
	local gearboxName = tostring(Sub(Sub(GearboxInfo, "Type"), "Name"))

	local gearboxKind = GearboxKindOf(gearboxName)

	--ONLY A TRUE MANUAL GETS THE STICK. See GearboxKindOf for why a substring test could not
	--decide this: an automated manual contains the word and has no clutch pedal.
	local isManual = gearboxKind == "manual"

	--NO ELECTRIC CAR HAS AN H-PATTERN AND A CLUTCH PEDAL, whatever gearbox Automation was made
	--to fit the engine that is being thrown away. This decides SUPPORTS_SHIFTER and the autoblip
	--below, and both would otherwise describe a car that does not exist: a shifter to row and a
	--throttle blip to match revs the driver never has to match.
	if isElectric then
		isManual = false
	end

	--A TORQUE CONVERTER, WHICH IS WHAT THIS FLAG ACTUALLY MEANS. It slows the shifts right down
	--and softens the downshifts, because that is what a slushbox feels like and what AC can
	--represent. **An automated manual and a dual clutch must NOT get it** - they are ordinary
	--clutches worked by the gearbox, and they change faster than a human, not slower. Before this
	--was one function an AMT got the slurred shift purely because its name contains "Auto".
	--
	--The CVT rides along because it has no discrete ratios to hold; its own branch below then
	--overrides the shift time to 30 ms, so this only reaches its cutoff handling.
	local isAutomatic = gearboxKind == "automatic" or gearboxKind == "cvt"

	--AC MODELS A TORQUE CONVERTER POORLY, so do not try to model one.
	--
	--Slow the shifts right down and protect the downshifts hard, which is what an automatic
	--feels like from the driver's seat and is achievable with what AC has. A floor rather
	--than a fixed figure, so a slow gearbox stays slow.
	--**THE 500 ms FLOOR IS GONE. Automation states this itself and states it longer.**
	--
	--It existed to MAKE an automatic feel slurred, on the assumption that Automation's gearDelay
	--was a generic figure. It is not: measured across fourteen exported cars it tracks the
	--gearbox precisely, over a fifty-fold range -
	--
	--    GearboxType_SequentialDblClutch_Name    9-10 ms
	--    GearboxType_Manual_Name               460-500 ms
	--    GearboxType_Auto_Name                     696 ms
	--
	--- so a torque-converter automatic already reports nearly 200 ms MORE than the floor would
	--have imposed, and the floor never fired on a real car. Keeping it could only ever have done
	--harm: the one case it changes anything is an automatic Automation says shifts quickly, and
	--overriding a measurement with a constant is the thing this exporter exists not to do.
	--
	--The gas cutoff below stays. That is a real property of a slushbox and Automation says
	--nothing about it.
	local shiftTime = shiftMs

	--EXCEPT A CVT, which was swept up by that and given the slowest shift in the file. It is
	--the one gearbox that never interrupts drive at all - there is no shift to feel - so the
	--steps standing in for the belt have to pass unnoticed. 30 ms is at the quick end of what
	--the library uses and is the point of the whole approach; leaving it at 500 would give a
	--car nine slurred changes instead of two.
	if isCvt then
		shiftTime = 30
	end

	--An electric two-speed sets its own, for the reasons beside the step constant.
	--
	--`!ev!` DOES NOT, and the distinction is the whole reason those numbers exist: they are
	--long because a 1.7:1 step is a violent thing to do to a motor, not because motors shift
	--slowly. A `!ev!` car keeps the gearbox Automation designed for it, with ordinary small
	--steps between the gears, so it keeps that gearbox's own change time too.
	local downShiftTime = shiftTime

	if electricMode == "twospeed" then
		shiftTime = ELECTRIC_SHIFT_UP_MS
		downShiftTime = ELECTRIC_SHIFT_DOWN_MS
	end

	out[#out + 1] = "[GEARBOX]"
	out[#out + 1] = string.format("CHANGE_UP_TIME=%.0f", shiftTime)
	out[#out + 1] = string.format("CHANGE_DN_TIME=%.0f", downShiftTime)
	--THE CUT MUST LAST THE SHIFT. This was a hardcoded 100 ms while the shift time beside it
	--is worked out per car, so the longer a car's gearchange the bigger the gap - and during
	--that gap the clutch is open with the throttle still applied, so the engine runs away and
	--re-engages against a mismatch. It chirps the tyres on every upshift.
	--
	--Measured across 107 installed cars, AUTO_CUTOFF_TIME / CHANGE_UP_TIME has a median of
	--1.04 and 89 percent of them cut for at least as long as the shift takes. Ours sat at
	--0.20 on an automatic and 0.69 on a dual clutch - the 5th and 7th percentile.
	--
	--Reported on keyboard, which is where it is worst: keyboard throttle is all or nothing,
	--so it stays wide open through the shift where a pedal would naturally lift. The keyboard
	--exposes this rather than causing it.
	out[#out + 1] = string.format("AUTO_CUTOFF_TIME=%.0f", shiftTime)

	--The one line that put paddles on every car ever exported
	if isManual then
		out[#out + 1] = "SUPPORTS_SHIFTER=1"
	else
		out[#out + 1] = "SUPPORTS_SHIFTER=0"
	end

	out[#out + 1] = "VALID_SHIFT_RPM_WINDOW=1000"
	out[#out + 1] = "CONTROLS_WINDOW_GAIN=0.4"
	out[#out + 1] = "INERTIA=0.02"
	out[#out + 1] = ""

	--STOPS A CARELESS DOWNSHIFT DESTROYING THE ENGINE. Every stock car carries this and we
	--carried none of it. OVERREV is how far past the limiter a downshift may take the engine
	--before AC refuses it, so a SMALLER number is stricter - and an automatic, which the
	--driver is not supposed to be able to over-rev at all, gets the strict one.
	out[#out + 1] = "[DOWNSHIFT_PROTECTION]"
	out[#out + 1] = "ACTIVE=1"
	out[#out + 1] = "DEBUG=0"

	if isAutomatic then
		out[#out + 1] = "OVERREV=100"
	else
		out[#out + 1] = "OVERREV=200"
	end

	out[#out + 1] = "LOCK_N=1"
	out[#out + 1] = ""
	out[#out + 1] = "[CLUTCH]"
	out[#out + 1] = string.format("MAX_TORQUE=%.0f", clutchTorque)
	out[#out + 1] = ""
	out[#out + 1] = "[AUTOCLUTCH]"
	out[#out + 1] = "UPSHIFT_PROFILE=NONE"
	out[#out + 1] = "DOWNSHIFT_PROFILE=DOWNSHIFT_PROFILE"
	out[#out + 1] = "USE_ON_CHANGES=1"

	--AN ELECTRIC CAR HAS NO CLUTCH, and AC has no way to say so - every car it loads has one,
	--so the closest true statement is a clutch the driver never touches. `FORCED_ON=1` takes it
	--away from the pedal entirely and hands every engagement to the car.
	--
	--THIS IS WHAT MADE THE TWO-SPEED UNDRIVEABLE. With `FORCED_ON=0` the driver was expected to
	--work a clutch that is not there, across a 2:1 step, so every shift slammed the driven axle -
	--spin on the way up, lock on the way down. It was read as a gearing fault and it was not:
	--the ratios were fine and the engagement was raw. The library's own electric car sets
	--`FORCED_ON=1`, and it only has one gear to worry about.
	if isElectric then
		out[#out + 1] = "FORCED_ON=1"
	else
		out[#out + 1] = "FORCED_ON=0"
	end
	--THE BAND THE AUTO CLUTCH ENGAGES OVER, and it has to be in the engine's own terms.
	--These were fixed at 1500 and 3000 while the rev range beside them is per car, so the
	--lower an engine revs the more of its range it spends with a slipping clutch: on a V8
	--limited to 4000 rpm the band ran to 75 percent of redline.
	--
	--Measured across 104 installed cars, MAX_RPM is a median 0.28 of the limiter (p10 0.19,
	--p90 0.47). Ours sat at the 99th percentile on that V8. Same shape as the shift cutoff
	--above - one value worked out per car sitting next to a related one left constant.
	local engineModel = Sub(Sub(TrimInfo, "EngineInfo"), "ModelInfo")
	local engineRpm = Sub(engineModel, "Results")
	local limiterRpm = NumberOr(Sub(engineRpm, "MaxRPM"),
		NumberOr(Sub(engineModel, "RPMLimit"), 7000))
	local idleRpm = NumberOr(Sub(engineRpm, "IdleSpeed"), 900)

	--Just off idle at the bottom, because that is where the clutch is taking up from.
	local clutchMin = idleRpm * 1.1
	local clutchMax = 0.28 * limiterRpm

	--A low-revving engine can otherwise end up with the two nearly touching.
	if clutchMax < clutchMin * 1.5 then
		clutchMax = clutchMin * 1.5
	end

	--AND THE ENGAGEMENT BAND GOES WITH IT. The figures above are worked out from an engine's
	--idle and redline - the rpm over which a clutch takes up drive from a motor that must not be
	--allowed to stall. None of that applies here: there is nothing to stall and nothing to slip,
	--and a band running to a few thousand rpm means the car pulls away through a slipping clutch
	--it does not have. The library's electric car uses 10 and 100, which is as close to "engaged
	--immediately" as the file can express, and that is what is copied.
	if isElectric then
		clutchMin = 10
		clutchMax = 100
	end

	out[#out + 1] = string.format("MIN_RPM=%.0f", clutchMin)
	out[#out + 1] = string.format("MAX_RPM=%.0f", clutchMax)
	out[#out + 1] = ""
	--THESE ARE MILLISECONDS, AND WE HAD BEEN WRITING FRACTIONS.
	--
	--`POINT_0` is how long the clutch takes to go fully in, `POINT_1` when it starts coming back
	--out, `POINT_2` when it is fully out. Written as 0.2 / 0.5 / 0.3 the whole movement was over
	--in half a millisecond, so the clutch did not take up drive, it SLAMMED - on every car this
	--exporter has ever produced, not only the electric ones.
	--
	--It stayed invisible because a normal gearbox steps about 1.25 between gears and a slammed
	--clutch across that is merely a jolt. Put a 1.7 step in front of it and the same fault locks
	--the driven wheels hard enough to leave two black lines down the road, which is how it was
	--finally seen - in a photograph, not in the data.
	--
	--Measured across 112 installed cars with ours excluded from the sample: POINT_0 median 15
	--(p10 10, p90 50), POINT_1 median 180 (88 to 290), POINT_2 median 265 (140 to 900). Not one
	--real car is below 1. **The house rule exists for exactly this** - these numbers were
	--invented instead of measured, and every export since has carried them.
	out[#out + 1] = "[DOWNSHIFT_PROFILE]"
	out[#out + 1] = "POINT_0=15"
	out[#out + 1] = "POINT_1=180"
	out[#out + 1] = "POINT_2=265"
	out[#out + 1] = ""
	--A CAR WITH A GEARSTICK DOES NOT BLIP ITS OWN THROTTLE.
	--
	--This was 1 on every car ever exported, which put "no need to blip the gas for
	--downshifts" on a four speed H-shifter road car. Measured across the 119 stock cars with
	--unpacked data it tracks the shifter, and not weakly:
	--
	--    H-shifter    electronic blip ON in  15 of 67   (22%)
	--    paddle/auto  electronic blip ON in  40 of 51   (78%)
	--
	--so the same flag that already decides SUPPORTS_SHIFTER decides this. It is a majority
	--rule rather than a certainty - 15 stock cars do have both - but it is right about four
	--times as often as a constant 1.
	out[#out + 1] = "[AUTOBLIP]"
	out[#out + 1] = isManual and "ELECTRONIC=0" or "ELECTRONIC=1"
	--Milliseconds again, and the same fault. A blip that lasts a fifth of a millisecond never
	--happens, so a downshift never matched revs and the WHEELS were left to drag the engine up
	--to speed through the new gear. That is what put the stripes on the road.
	--Fleet medians over the same 112 cars: 20 / 130 / 180.
	out[#out + 1] = "POINT_0=20"
	out[#out + 1] = "POINT_1=130"
	out[#out + 1] = "POINT_2=180"
	out[#out + 1] = "LEVEL=0.8"

	--Shift points for the automatic-gearbox assist. Up just under the limiter, down low
	--enough that the engine lands back on the torque curve rather than below it.
	local engineResults = Sub(Sub(Sub(TrimInfo, "EngineInfo"), "ModelInfo"), "Results")
	local limiter = NumberOr(Sub(engineResults, "MaxRPM"), 7000)
	local peakTorqueRPM = NumberOr(Sub(engineResults, "PeakTorqueRPM"), limiter * 0.6)

	out[#out + 1] = ""
	--ON AN ELECTRIC CAR BOTH OF THESE BELONG TO THE MOTOR, not to the engine Automation
	--modelled - its redline is a third lower and shifting there would leave the ceiling unused.
	--For where the down point sits and why, see ELECTRIC_TORQUE_RPM_FRACTION.
	if isElectric and motor ~= nil then
		limiter = motor.maxRpm
		peakTorqueRPM = motor.maxRpm * ELECTRIC_TORQUE_RPM_FRACTION
	end

	local autoUp = limiter * AUTO_SHIFT_UP_FRACTION

	--A CVT HOLDS THE ENGINE AT PEAK POWER, it does not rev each step out to the limiter.
	--
	--Reported 2026-09-13 as CVTs on the automatic shifter being too slow. Run to 97% of the
	--limiter, every one of the fourteen steps swung the engine between there and a step below,
	--which on a car whose power peaks well short of the limiter is most of the pull spent off
	--the peak. So the upshift is set half a step above peak power and the engine sweeps a band
	--centred on it - which is what the belt in the car being imitated does under full throttle.
	--Never past the old point, so an engine that peaks at the limiter is unchanged.
	if isCvt and type(GEARING.ratios) == "table" and #GEARING.ratios >= 2
		and GEARING.ratios[2] > 0 then
		local peakPowerRPM = NumberOr(Sub(engineResults, "PeakPowerRPM"), limiter * 0.85)
		local step = GEARING.ratios[1] / GEARING.ratios[2]
		local centred = peakPowerRPM * math.sqrt(step)

		if centred < autoUp then
			autoUp = centred
		end
	end

	out[#out + 1] = "[AUTO_SHIFTER]"
	out[#out + 1] = string.format("UP=%.0f", autoUp)
	out[#out + 1] = string.format("DOWN=%.0f", peakTorqueRPM * AUTO_SHIFT_DOWN_OF_TORQUE_RPM)
	out[#out + 1] = "SLIP_THRESHOLD=0.95"
	--Measured across the 94 mods that set it: median 0.190, range 0.0 to 0.56. A longer
	--cutoff is a softer, slower shift, which is the part of an automatic AC can actually
	--represent - it has no torque converter, and nothing in 850 installed cars implements one.
	--
	--EXCEPT A CVT, which counts as an automatic above and so was cutting the throttle for 0.3 s
	--at EVERY step - thirteen of them on a full-range pull, about four seconds with the throttle
	--shut. That was the whole of "too slow". A CVT never interrupts drive, so its cut matches the
	--30 ms step itself.
	out[#out + 1] = string.format("GAS_CUTOFF_TIME=%.2f", GasCutoffTime(gearboxName))

	out[#out + 1] = ""
	out[#out + 1] = "[DAMAGE]"
	out[#out + 1] = "RPM_WINDOW_K=100"

	return JoinLines(out)
end


------------------------------------------------------------------------------------
-- brakes.ini
------------------------------------------------------------------------------------

--HANDBRAKE MARGIN over the torque that just locks a rear wheel at rest. The lock figure uses
--Automation's raw rear grip and the STATIC load; AC's tyre grows grip less than linearly with
--load and the car pitches forward as it slows, both of which make a rear wheel easier to lock
--than this, so a quarter over is comfortably enough without being a brick wall.
local HANDBRAKE_LOCK_MARGIN = 1.25

function CACExporter.BuildBrakesIni(CarCalculator)
	-- GetBrakingForces returns two TABLES, not two numbers - the figure is on
	-- .BrakingTorque. Getting this wrong is why brakes.ini silently did not appear.
	--
	--**BOTH FIGURES ARE PER WHEEL, AND SO IS AC'S.** AC gives each front wheel MAX_TORQUE x
	--FRONT_SHARE and each rear wheel the remainder, so MAX_TORQUE = front + rear reproduces
	--Automation exactly. Settled two ways: installed cars read per wheel can brake at a median
	--1.54 g and read as a whole-car figure only 0.77 g, too little to lock a tyre; and
	--Automation's own 100-0 distances are impossible per axle on every car checked - the Beret
	--stops in 57.0 m, 0.69 g, where per-axle torque could only manage 0.46 g.
	local frontBrakes, rearBrakes = SafeCall(CarCalculator.GetBrakingForces, CarCalculator)

	local front = Sub(frontBrakes, "BrakingTorque")
	local rear = Sub(rearBrakes, "BrakingTorque")

	if not IsNumber(front) or not IsNumber(rear) then
		return nil
	end

	local total = front + rear

	if not (total > 0) then
		return nil
	end

	local frontShare = front / total

	--THE HANDBRAKE HAS TO LOCK A REAR WHEEL, or it does nothing.
	--
	--Twice the rear service torque was the whole rule, on the reasoning that a car's rear brakes
	--are sized to its rear load. That held on 14 of the 15 cars exported so far and failed on
	--the Rolypoly, whose rears are small against a heavy rear: 1219 Nm of handbrake against
	--1743 Nm to lock a wheel, so pulling it did very little.
	--
	--So the lock torque is worked out directly - the rear wheel's static load, times its grip,
	--times its radius - and the handbrake is whichever is larger: twice the service torque as
	--before, or that lock torque with a margin. A car the old rule already served comes out
	--unchanged. Same calls BuildTyresIni makes, so nothing here is new to the API.
	local handbrake = rear * 2.0

	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local rearParams = SafeCall(CarCalculator.GetRearTyreParameters, CarCalculator)
	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local dynamicCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)

	local totalMass = NumberOr(Sub(Sub(TrimInfo, "CachedCG"), "TotalMass"),
		NumberOr(Sub(Sub(TrimInfo, "Results"), "Weight"), 0))
	local wheelbase = NumberOr(Sub(carParameters, "length"), 0)
	local lF = NumberOr(Sub(dynamicCG, "l_f"), wheelbase * 0.5)
	local rearRadius = NumberOr(Sub(rearParams, "r_r"),
		NumberOr(Sub(Sub(Sub(TrimInfo, "TyreDetails"), "Rear"), "OverallDiameter"), 620) * 0.0005)
	local rearGrip = NumberOr(Sub(rearParams, "u_xr"), NumberOr(Sub(rearParams, "u_xr_Export"), 1.10))

	local lockTorque = 0
	local lockPerMetre = 0

	if totalMass > 0 and wheelbase > 0 then
		--l_f is the CG's distance from the front axle, so the rear carries l_f / wheelbase
		local rearCornerN = totalMass * (lF / wheelbase) * 0.5 * 9.81

		lockPerMetre = rearCornerN * rearGrip
		lockTorque = lockPerMetre * rearRadius
	end

	local serviceFloor = handbrake

	if lockTorque * HANDBRAKE_LOCK_MARGIN > handbrake then
		handbrake = lockTorque * HANDBRAKE_LOCK_MARGIN
	end

	--THE LOCK TORQUE SCALES WITH THE TYRE RADIUS, and the radius here is the one Automation
	--QUOTES. The DLL measures the tyre that was drawn - 0.555 m on the parade float against a
	--quoted 0.305 - so the handbrake goes out as a formula it finishes: the larger of twice the
	--service torque and the margin times the lock torque at the measured radius.
	local handbrakeText = string.format("@@GEO:TYRE_FIT_REAR|%.0f|0|%.4f|0|%.0f@@",
		handbrake, lockPerMetre * HANDBRAKE_LOCK_MARGIN, serviceFloor)

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = string.format("; Per wheel: front %.1f Nm, rear %.1f Nm", front, rear)
	out[#out + 1] = string.format("; Handbrake sized to lock a rear wheel at rest with a %.0f%% margin",
		(HANDBRAKE_LOCK_MARGIN - 1) * 100)
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=2"
	out[#out + 1] = ""
	out[#out + 1] = "[DATA]"
	out[#out + 1] = string.format("MAX_TORQUE=%.0f", total)
	out[#out + 1] = string.format("FRONT_SHARE=%.3f", frontShare)
	out[#out + 1] = "HANDBRAKE_TORQUE=" .. handbrakeText
	--BRAKE BIAS FROM THE COCKPIT, ON EVERY CAR.
	--
	--This used to follow the stock fleet, which splits by gearbox - 26 of 67 H-shifter cars have
	--it against 37 of 51 paddle cars - so manuals were written without it. The user's call, on
	--2026-09-12, is that an exported car is a starting point people tune, and a control that is
	--missing can only be added by exporting again. Availability, not the default: the bias still
	--ships at Automation's own split.
	out[#out + 1] = "COCKPIT_ADJUSTABLE=1"
	out[#out + 1] = "ADJUST_STEP=0.5"

	return JoinLines(out)
end


------------------------------------------------------------------------------------
-- electronics.ini
------------------------------------------------------------------------------------

-- Automation grades its assists by quality rather than by parameter, so the slip
-- limits below are AC-side presets. Only whether each system exists is exported data.
function CACExporter.BuildElectronicsIni(CarCalculator)
	local Assist = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Assist")

	if type(Assist) ~= "table" then
		return nil
	end

	local hasABS = Sub(Assist, "HasABS") == true
	local hasTCS = Sub(Assist, "HasTCS") == true

	--A CAR WITH NEITHER SAYS SO, rather than saying nothing.
	--
	--Writing no file at all was read by AC as "no opinion", and the player's own assist
	--settings filled the gap - a car with no ABS and no traction control in Automation
	--turned up with both. An absent file is not a statement.
	--
	--AND NEITHER IS A FLAG WITHOUT ITS PARAMETERS. PRESENT=0 stops the car SHIPPING the
	--assist; it does not stop a player forcing one on, which anyone on a keyboard does. AC
	--then runs the controller from this file anyway, and with SLIP_RATIO_LIMIT missing it
	--reads as zero: any slip at all trips it. That is a traction control that cuts all
	--power the moment a wheel turns, and an ABS that releases the brakes the moment they
	--bite - which is exactly what a car with neither did, on a keyboard, with assists on.
	--
	--Every stock car writes the full parameter set regardless: 51 of 51 with ABS PRESENT=0
	--and 63 of 63 with traction control PRESENT=0 still carry SLIP_RATIO_LIMIT, RATE_HZ and
	--CURVE. Not a majority - all of them. So the flags say what the car has, and the numbers
	--below are always there to say how it behaves if someone switches one on anyway.
	--
	--The values are the stock medians across 98-101 cars, and one set serves both cases: a
	--forced assist on a car without one should behave like the assist on a car with one.
	--
	--MIN_SPEED_KMH IS THE EXCEPTION, and deliberately below the stock range. The fleet
	--median is 40 and its minimum 20, on the reasoning that traction control policing a
	--standing start is where it is least wanted. That reasoning is for a wheel. On a
	--keyboard the launch is exactly where wheelspin happens and exactly where the assist
	--is worth having, so the user asked for it back at 5 - which is where it was before.

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Assist package: " .. tostring(Sub(Assist, "Name"))
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=1"

	out[#out + 1] = ""
	out[#out + 1] = "[ABS]"
	--No RAMP_SPEED: not one of the 103 stock electronics.ini carries that key, in either
	--section. AC's ABS and TC take SLIP_RATIO_LIMIT, CURVE, RATE_HZ and MIN_SPEED_KMH.
	out[#out + 1] = "SLIP_RATIO_LIMIT=0.11"
	--THREE STEPS, THROUGH THE CURVE - see AbsLut below for the measurement. The flat limit
	--above is still written because every stock car writes both.
	out[#out + 1] = "CURVE=abs.lut"
	out[#out + 1] = "RATE_HZ=200"
	out[#out + 1] = "PRESENT=" .. (hasABS and "1" or "0")
	out[#out + 1] = "ACTIVE=" .. (hasABS and "1" or "0")

	out[#out + 1] = ""
	out[#out + 1] = "[TRACTION_CONTROL]"
	out[#out + 1] = "SLIP_RATIO_LIMIT=0.12"
	out[#out + 1] = "CURVE=traction_control.lut"
	out[#out + 1] = "RATE_HZ=120"
	out[#out + 1] = "PRESENT=" .. (hasTCS and "1" or "0")
	out[#out + 1] = "ACTIVE=" .. (hasTCS and "1" or "0")
	out[#out + 1] = "MIN_SPEED_KMH=5"

	return JoinLines(out)
end



------------------------------------------------------------------------------------
-- abs.lut and traction_control.lut - the assist STEPS
------------------------------------------------------------------------------------
--
--HOW AC MAKES AN ASSIST ADJUSTABLE, measured rather than invented. The obvious guess is a
--setup.ini section, and that guess is WRONG: across 112 readable setup.ini files, **not one**
--has an [ABS] or [TRACTION_CONTROL] section. An earlier attempt at adjustable turbo boost died
--exactly there - a plausible setup section no car uses - see [[ac-adjustable-turbo]].
--
--What cars actually do is point CURVE at a lut of LEVEL to SLIP RATIO LIMIT:
--
--    actk_lancia_037_str   1|0.13  2|0.20  3|0.27
--    bmw_v12lmr            1|0.1   2|0.14  3|0.18  4|0.24
--
--Measured over every car in the fleet that has one - 30 with a TC curve, 12 with an ABS curve:
--
--    the curve ASCENDS       25 of 30 TC, 11 of 12 ABS
--                            so level 1 is the TIGHTEST, allowing least slip, and the top
--                            level intervenes least
--    TC   level 1 median 0.080   top level median 0.200
--    ABS  level 1 median 0.080   top level median 0.190
--
--AC DEFAULTS TO THE TOP LEVEL, which is the whole reason these numbers look the way they do.
--
--The first version put the car's existing value in the MIDDLE - 0.12 for TC, 0.11 for ABS -
--reasoning that nothing would change unless the driver moved the setting. **Wrong: the car
--arrived on level 3 of 3.** Confirmed in game, both assists showing "3" selected on a fresh
--export, so every car silently got the LOOSEST of the three and the exporter had changed
--behaviour it promised not to touch.
--
--So the TOP step is what the car ships today, and the other two step DOWN from it:
--
--    TC    1|0.06   2|0.09   3|0.12      3 is today's SLIP_RATIO_LIMIT
--    ABS   1|0.06   2|0.08   3|0.11      3 is today's SLIP_RATIO_LIMIT
--
--Which means the default is unchanged behaviour, and the two other settings are MORE
--intervention - which is the direction a driver reaching for an assist actually wants. Nothing
--is looser than the car was, so no car is quietly given more wheelspin than it had.
--
--The curve still ascends, as 25 of 30 TC and 11 of 12 ABS curves in the fleet do, so level 1
--remains the tightest and a driver used to other AC cars finds it where they expect.
--
--No setup.ini entry is needed or wanted: the level is chosen in game, which is why no car
--writes one.
function AbsLut()
	return JoinLines({ "1|0.06", "2|0.08", "3|0.11" })
end


function TractionControlLut()
	return JoinLines({ "1|0.06", "2|0.09", "3|0.12" })
end


------------------------------------------------------------------------------------
-- car.ini
------------------------------------------------------------------------------------

-- Newton's method. The math library is not proven to exist in this sandbox, and the
-- inertia solve below needs a square root.
local function SquareRoot(value)
	if not IsNumber(value) or value <= 0 then
		return 0
	end

	local guess = value

	if guess > 1 then
		guess = value * 0.5
	end

	for _ = 1, 40 do
		guess = 0.5 * (guess + value / guess)
	end

	return guess
end


-- The inertia tensor, computed from Automation's own mass vectors rather than guessed
-- off the body box. CachedCG.AllVectors is about 17 named point masses, each with a
-- longitudinal Y and a height Z in centimetres, and they sum exactly to TotalMass.
--
-- AC does not take an inertia tensor. It takes three box dimensions and derives the
-- tensor itself, as a solid cuboid of TOTALMASS:
--     I_pitch = m/12 (height^2 + length^2)
--     I_yaw   = m/12 (width^2  + length^2)
--     I_roll  = m/12 (width^2  + height^2)
-- so the real moments are converted back into the equivalent box by inverting that:
--     width^2 = 6*sumI/m - 12*I_pitch/m, and likewise for the other two.
--
-- The vectors carry no lateral position, so roll inertia alone would come out far too
-- low. The unsprung masses are therefore placed at half-track, which is the dominant
-- lateral contribution; the rest of the car really does sit near the centreline.
-- The car's real outside dimensions, in metres. Automation carries all three - the
-- footprint and the body height - and they agree exactly with the bounding box the SDK
-- hands the DLL (1.631 x 1.131 x 3.991 for the Bweb). Field nesting is not certain, so
-- every plausible path is tried.
local function BodyDimensions(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local Body = Sub(TrimInfo, "Body")
	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local footPrint = Sub(carParameters, "FootPrint")

	local function Pick(name)
		local value = Sub(footPrint, name)

		if not IsNumber(value) then
			value = Sub(TrimInfo, "FootPrint" .. name)
		end

		if not IsNumber(value) then
			value = Sub(Body, "FootPrint" .. name)
		end

		return value
	end

	local width = Pick("Width")
	local length = Pick("Length")

	local height = Sub(TrimInfo, "Height")

	if not IsNumber(height) then
		height = Sub(Body, "Height")
	end

	if not (IsNumber(width) and IsNumber(length) and IsNumber(height)) then
		return nil
	end

	-- Centimetres, like everything dimensional in Automation
	width = width * 0.01
	length = length * 0.01
	height = height * 0.01

	if width < 1.0 or width > 2.6 or length < 2.5 or length > 6.5
			or height < 0.8 or height > 2.3 then
		return nil
	end

	return width, height, length
end


function CACExporter.InertiaBox(CarCalculator, totalMass)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local vectors = Sub(Sub(TrimInfo, "CachedCG"), "AllVectors")

	-- The car's own dimensions come first, because the mass-vector route below is
	-- demonstrably too low. Point masses carry no inertia of their own, and the chassis
	-- and bodywork - which are spread over the whole car - arrive as two or three points
	-- near the middle, so the sum lands at less than half the true figure: 522 kg.m2 of
	-- pitch inertia for the Bweb against 1115 from the standard m*a*b rule. A uniform box
	-- of the real body gives 1119, and every stock AC car's INERTIA is its real outside
	-- dimensions (Lancia 037: 1.85 x 1.14 x 3.89 against a 1.85 x 3.89 m car).
	local bodyWidth, bodyHeight, bodyLength = BodyDimensions(CarCalculator)

	if bodyWidth ~= nil then
		return bodyWidth, bodyHeight, bodyLength
	end

	if type(vectors) ~= "table" then
		return nil
	end

	local mass, sumY, sumZ = 0, 0, 0

	for _, v in pairs(vectors) do
		local m = Sub(v, "Mass")
		local y = Sub(v, "Y")
		local z = Sub(v, "Z")

		if IsNumber(m) and IsNumber(y) and IsNumber(z) and m > 0 then
			mass = mass + m
			sumY = sumY + m * y
			sumZ = sumZ + m * z
		end
	end

	if not (mass > 0) then
		return nil
	end

	local cgY = sumY / mass
	local cgZ = sumZ / mass

	local pitch, yaw, roll = 0, 0, 0

	for _, v in pairs(vectors) do
		local m = Sub(v, "Mass")
		local y = Sub(v, "Y")
		local z = Sub(v, "Z")

		if IsNumber(m) and IsNumber(y) and IsNumber(z) and m > 0 then
			local dy = (y - cgY) * 0.01
			local dz = (z - cgZ) * 0.01

			pitch = pitch + m * (dy * dy + dz * dz)
			yaw = yaw + m * dy * dy
			roll = roll + m * dz * dz
		end
	end

	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

	local frontHalf = NumberOr(Sub(carParameters, "FrontTrackWidth"), 1.4) * 0.5
	local rearHalf = NumberOr(Sub(carParameters, "RearTrackWidth"), 1.4) * 0.5

	local frontUnsprung = NumberOr(Sub(Sub(vectors, "FrontUnsprung"), "Mass"), 0)
	local rearUnsprung = NumberOr(Sub(Sub(vectors, "RearUnsprung"), "Mass"), 0)

	local lateral = frontUnsprung * frontHalf * frontHalf
					+ rearUnsprung * rearHalf * rearHalf

	yaw = yaw + lateral
	roll = roll + lateral

	local m = NumberOr(totalMass, mass)
	local sum = pitch + yaw + roll

	local width2 = 6 * sum / m - 12 * pitch / m
	local height2 = 6 * sum / m - 12 * yaw / m
	local length2 = 6 * sum / m - 12 * roll / m

	if not (width2 > 0) or not (height2 > 0) or not (length2 > 0) then
		return nil
	end

	return SquareRoot(width2), SquareRoot(height2), SquareRoot(length2)
end


--WHAT THE CAR IS ACTUALLY BURNING, AND WHAT THAT COSTS IT IN WEIGHT AND RANGE.
--
--Automation offers six fuels and five petrol grades, and every one of them arrives with its own
--physics under `EngineInfo.ModelInfo.Fuel`: Density in kg per litre, Energy in kJ per kg, plus
--the stoichiometric ratio, octane and whether it is leaded. Nothing here is guessed.
--
--The engine side needs no help - Automation has already priced the octane into the power curve,
--which is what an octane rating is for. What does not survive the export is everything the fuel
--weighs and everything it carries:
--
--    premium unleaded   0.755 kg/l   46400 kJ/kg   35032 kJ per litre
--    E70 racing blend   0.779 kg/l   34800 kJ/kg   27113 kJ per litre  (-23%)
--
--A LITRE IN AC IS A FIXED MASS, and that is the whole difficulty. There is no fuel-density key:
--not in acs.exe, not in CSP's binary, not in CSP's Lua API - checked again on 2026-09-17, and
--the two library cars that write `[FUEL_EXT] KG_PER_LITER` are getting nothing for it. So a
--litre of methanol and a litre of petrol weigh the same to the game.
--
--THE ANSWER IS TO SPEND THE TANK IN AC'S OWN LITRES. A litre of AC fuel is 0.75 kg, so a 50
--litre methanol tank is 39.6 kg, and 39.6 kg of AC fuel is 52.8 of its litres. Written that way
--the car carries the right mass at the start, sheds it at the right rate, and is empty at the
--right moment; the cost is that the fuel readout counts petrol-equivalent litres, which is 0.7%
--from the typed figure on petrol and 50% on nitromethane.
--
--0.75 kg/l IS THE ONE NUMBER HERE NOT READ FROM DATA. It is AC's long-published figure and
--nothing in the files can confirm it - the constant is compiled in. To check it: load a car,
--note its mass, refuel by a known amount and divide. If it turns out to be 0.73 every scale
--below is 3% out, which is still far closer than ignoring the fuel type entirely.
AC_LITRE_KG = 0.75

--The fuel the CONSUMPTION fit was made against: Automation's premium unleaded 95, which is what
--18 of the 21 cars exported here run. Holding the reference there means an ordinary petrol car's
--consumption comes out exactly as it did before this existed, and only a car on something else
--moves.
REFERENCE_ENERGY_PER_LITRE = 0.755 * 46400


function FuelProperties(CarCalculator)
	local fuel = Sub(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
		"EngineInfo"), "ModelInfo"), "Fuel")

	local density = NumberOr(Sub(fuel, "Density"), 0)
	local energy = NumberOr(Sub(fuel, "Energy"), 0)

	--A car whose dump carries no fuel table at all behaves exactly as it did before: petrol's
	--own numbers, both scales at 1.
	if not (density > 0.05) or not (energy > 100) then
		density = 0.755
		energy = 46400
	end

	local perLitre = density * energy

	return {
		name = tostring(Sub(fuel, "Name")),
		typeName = tostring(Sub(fuel, "Type")),
		shortName = tostring(Sub(fuel, "ShortName")),
		octane = NumberOr(Sub(fuel, "Octane"), 0),
		leaded = Sub(fuel, "Leaded") == true,
		density = density,
		energy = energy,
		energyPerLitre = perLitre,

		--Litres of AC fuel per litre of the real thing, so the mass comes out right.
		volumeScale = density / AC_LITRE_KG,

		--And how much more volume it takes to do the same work.
		energyScale = REFERENCE_ENERGY_PER_LITRE / perLitre
	}
end


--THE FORCE FEEDBACK GAIN, FROM THE LOAD ON THE STEERED WHEELS.
--
--This was a flat 2.0, the median of 111 stock cars, and on an 8.8 tonne bus it was violent
--enough to injure the person driving it. The force AC puts on the rim comes from the front
--tyres' aligning torque, and that grows with the load on them: the bus carries 4144 kg on
--its front axle against a median car's 522, so the same gain asked the wheel for about
--eight times the force. It clipped, and a clipped wheel with nothing to damp it slams from
--one side to the other - the oscillation that was reported.
--
--THE FLEET ALREADY ANSWERS THIS, within its own range. Over the 123 installed cars whose data
--can be read, FFMULT falls with front-axle load at a log-log slope of -0.48 (r -0.38): median
--3.5 below 500 kg on the front, 1.96 at 500-700, 1.82 at 700-900, 1.66 above. So:
--
--  * up to the median front load, 2.0 as before - nothing a normal car does changes;
--  * above it, the fleet's own slope, up to the heaviest front axle the fleet has (1500 kg).
--    That lands at 1.21, and the car actually sitting there - a 2.8 t Bentley - runs 1.26;
--  * PAST THE FLEET, NO EXTRAPOLATION. Nobody has published a gain for four tonnes on a front
--    axle, so the rim force is held where the heaviest car in the fleet puts it: the gain
--    falls in direct proportion to the load. A bus then steers with the weight of a heavy
--    saloon, which is also what power steering does for a real one.
--
--A FLEET MEDIAN IS A RULE ABOUT THE FLEET. That is the lesson the same bus taught about
--rolling resistance and tyre rate, and this is the fourth time it has applied.
function FfbGain(frontLoadKg)
	local MEDIAN_FRONT, MEDIAN_GAIN, SLOPE = 522, 2.0, -0.48
	local FLEET_MAX_FRONT = 1500

	local load = frontLoadKg or MEDIAN_FRONT

	if load <= MEDIAN_FRONT then
		return MEDIAN_GAIN
	end

	local inFleet = math.min(load, FLEET_MAX_FRONT)
	local gain = MEDIAN_GAIN * (MEDIAN_FRONT / inFleet) ^ -SLOPE

	if load > FLEET_MAX_FRONT then
		gain = gain * FLEET_MAX_FRONT / load
	end

	return math.max(gain, 0.1)
end


function CACExporter.BuildCarIni(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local CachedCG = Sub(TrimInfo, "CachedCG")

	-- CachedCG.TotalMass is the car with its 80 kg driver and its moveable load, which
	-- is the nearest thing Automation has to AC's with-driver convention, and it is the
	-- same mass the inertia above is computed from.
	local totalMass = NumberOr(Sub(CachedCG, "TotalMass"),
						NumberOr(Sub(Sub(TrimInfo, "Results"), "Weight"), 1000))

	local width, height, length = CACExporter.InertiaBox(CarCalculator, totalMass)

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=1"
	out[#out + 1] = ""
	out[#out + 1] = "[INFO]"
	out[#out + 1] = "SCREEN_NAME=" .. tostring(Sub(Sub(Sub(CarCalculator, "CarInfo"), "PlatformInfo"), "Name"))
			.. " " .. tostring(Sub(TrimInfo, "Name"))
	out[#out + 1] = ""
	out[#out + 1] = "[BASIC]"
	--The model is drawn from the ground up and centred on the WHEELBASE MIDPOINT, while
	--AC's physics origin is the centre of gravity. Both axes need correcting:
	--  Y: down by the CG height, as every stock car does (Lancia 037: -0.5 on a 0.5 m CG).
	--  Z: the CG sits l_f behind the front axle, so it is (wheelbase/2 - l_f) from the
	--     model origin - 0.107 m behind it on the Bweb. Stock cars carry a Z offset too.
	local offsetCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)
	local offsetParams = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local offsetWheelbase = NumberOr(Sub(offsetParams, "length"), 2.5)
	local offsetLF = NumberOr(Sub(offsetCG, "l_f"), offsetWheelbase * 0.5)

	out[#out + 1] = string.format("GRAPHICS_OFFSET=0,%.4f,%.4f",
		-CentreOfGravityHeight(CarCalculator),
		offsetLF - offsetWheelbase * 0.5)
	out[#out + 1] = "GRAPHICS_PITCH_ROTATION=0"
	out[#out + 1] = string.format("TOTALMASS=%.0f", totalMass)

	if IsNumber(width) then
		--The DLL substitutes the body it actually measured. These figures are the fallback,
		--and on the Bweb they are the mass-vector sum described above - 1.05 x 0.98 x 2.66
		--against a car that really measures 1.63 x 1.13 x 3.99, because FootPrint came back
		--empty and this route lands at less than half the truth.
		out[#out + 1] = string.format("INERTIA=@@GEO:INERTIA|%.3f,%.3f,%.3f@@", width, height, length)
	else
		out[#out + 1] = "INERTIA=1.20,1.20,3.00     ; fallback, mass vectors unavailable"
	end

	--AC logs a KEY_NOT_FOUND for every one of these and then carries on with whatever was
	--left in memory, so the camera positions in particular are worth writing rather than
	--leaving to chance. Heights are hung off the CG so they scale with the car.
	--Where the driver's eyes sit, in model space, i.e. measured up from the ground. Stock
	--road cars put them at 0.96 to 1.08 - about 0.8 of the body height - and offset to the
	--driver's side by roughly 0.2 of the body width (E30 0.313, mx5 0.343, Lancia 0.329).
	--Hanging this off the CG instead gave 0.63, which is far too low and pointed the view
	--into the bodywork.
	local eyeWidth, eyeBodyHeight = BodyDimensions(CarCalculator)

	local eyeHeight = 0.95
	local eyeSide = 0.32

	if IsNumber(eyeBodyHeight) then
		eyeHeight = eyeBodyHeight * 0.80
	end

	if IsNumber(eyeWidth) then
		eyeSide = eyeWidth * 0.20
	end

	--AUTOMATION PLACES THESE ITSELF, so the fractions above are only a fallback.
	--
	--It hands the plugin a driver camera and a bonnet camera through AddCameraPositions, and
	--those are the car's own - where the person who built it decided the eye and the bonnet
	--view belong. Everything above was a guess from the body's bounding box, and on the test
	--car it disagreed: the guess put the eye at 0.32, 0.95 while Automation says 0.40, 1.13
	--once lifted onto the ground datum, and it centred the bonnet camera on x=0 where
	--Automation puts it over the driver's side.
	--
	--The DLL lifts the driver camera onto the same ground datum the body is lifted by, so
	--these arrive in the model's own space, which is what car.ini wants.
	--
	--BUMPER stays a convention: Automation offers no bumper camera, only these two.
	out[#out + 1] = ""
	out[#out + 1] = "[GRAPHICS]"
	out[#out + 1] = string.format(
		"DRIVEREYES=@@GEO:EYE_X|%.4f@@,@@GEO:EYE_Y|%.4f@@,@@GEO:EYE_Z|-0.10@@",
		eyeSide, eyeHeight)
	out[#out + 1] = "ONBOARD_EXPOSURE=38"
	out[#out + 1] = "OUTBOARD_EXPOSURE=30"
	out[#out + 1] = "ON_BOARD_PITCH_ANGLE=-2.0"
	--ON THE CAR'S OWN NOSE. The 1.90 this used to be is the fleet MEDIAN dressed up as a
	--measurement: right for a normal saloon, and the same distance ahead of a kart as of a
	--5.6 m truck. The DLL measures the body, so the token carries the real front and 1.90
	--survives only as the fallback.
	out[#out + 1] = string.format("BUMPER_CAMERA_POS=0.00,%.4f,@@GEO:NOSE_Z|1.9000@@",
		eyeHeight * 0.45)
	out[#out + 1] = "BUMPER_CAMERA_PITCH=0.0"
	out[#out + 1] = string.format(
		"BONNET_CAMERA_POS=@@GEO:BONNET_X|0.00@@,@@GEO:BONNET_Y|%.4f@@,@@GEO:BONNET_Z|0.90@@",
		eyeHeight * 0.92)
	--LEVEL, which is what half the fleet uses. -4.0 tilted every car's hood view down: the
	--fleet runs -24.0 to +3.4 with a median of 0.0, and nothing about a given car told us to
	--pick -4. The position comes from Automation's own hood camera fixture, so only the angle
	--was ever ours to choose.
	out[#out + 1] = "BONNET_CAMERA_PITCH=0.0"
	out[#out + 1] = "CHASE_CAMERA_PITCH=0"
	--The virtual mirror sits above the eye and a little ahead of it, on the car's centreline
	out[#out + 1] = string.format("MIRROR_POSITION=0.00,@@GEO:MIRROR_Y|%.4f@@,0.40",
		eyeHeight * 0.97)
	out[#out + 1] = "VIRTUAL_MIRROR_ENABLED=1"
	out[#out + 1] = "SHAKE_MUL=1.5"
	out[#out + 1] = "USE_ANIMATED_SUSPENSIONS=0"
	out[#out + 1] = "FUEL_LIGHT_MIN_LITERS=3"
	out[#out + 1] = ""
	out[#out + 1] = "[CONTROLS]"
	--THE FORCE FEEDBACK GAIN - see FfbGain. 2.0 for any car up to a median load on its front
	--axle, which is what every car got before, and less as the steered wheels carry more.
	local frontLoad = totalMass * (offsetWheelbase - offsetLF) / offsetWheelbase
	out[#out + 1] = string.format("; Force feedback: %.0f kg on the front axle", frontLoad)
	out[#out + 1] = string.format("FFMULT=%.2f", FfbGain(frontLoad))

	--STEER ASSIST OFF, AND THIS IS THE ONE THAT MADE THE WHEEL OSCILLATE.
	--
	--It applies a corrective steering torque. Set to 0.1 it fought the driver, and the two
	--together - the driver's correction and the assist's - oscillated: violent shaking any time
	--the car was asked to go straight. Confirmed by the user setting it to 0 by hand.
	--
	--The evidence that pinned it was theirs, not a measurement: the car was FINE ON KEYBOARD,
	--so nothing in the physics was wrong, and no stock car or mod did it, so it was something
	--this exporter wrote rather than a wheel setting. That pair of facts is worth more than
	--every geometry figure measured while hunting this.
	--
	--0.1 was not obviously wrong - nine stock cars use exactly it - but nine of a hundred is a
	--gamepad-oriented minority, and most of the fleet leaves it alone.
	out[#out + 1] = "STEER_ASSIST=0"
	--STEER_LOCK is degrees from CENTRE TO ONE SIDE, not lock to lock. The stock cars say so
	--in as many words - ad_sodi_rt10 carries "STEER_LOCK=100 ;Real car's steer lock from
	--center to right" - and their range runs 100 for a kart, 180 for an LMP, 270 for a road
	--911, up to 450. With STEER_RATIO the pair fix the front wheel angle at full lock,
	--which is LOCK / RATIO.
	--
	--Automation models none of this, so the default here is a convention. The one real
	--constraint it does expose is the front TYRE WIDTH: a wide tyre runs out of arch before
	--a narrow one, so it cannot turn as far. Thirty-two degrees of wheel angle on a narrow
	--tyre down to twenty-two on a very wide one, times the ratio.
	--
	--The user can override it in the exporter's Steering Lock box, which is what the token
	--carries; this is only what happens when that says auto.
	local steerRatio = 14

	local frontTyreMm = NumberOr(Sub(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
		"TyreDetails"), "Front"), "Width"), 205)

	local wheelAngle = 32 - 10 * math.min(1, math.max(0, (frontTyreMm - 165) / 170))
	local steerLock = math.floor(wheelAngle * steerRatio + 0.5)

	if steerLock < 120 then steerLock = 120 end
	if steerLock > 540 then steerLock = 540 end

	out[#out + 1] = string.format("STEER_LOCK=@@GEO:STEER_LOCK|%d@@", steerLock)
	out[#out + 1] = string.format("STEER_RATIO=%d", steerRatio)
	--HOW MUCH RACK TRAVEL A TURN OF THE WHEEL BUYS, which is what AC turns into steering
	--force. This was 0.0032, and only ONE of the 107 installed cars was higher - a value
	--sitting at the 99th percentile of a distribution running 0.00142 at p10 to 0.0029 at
	--p90. Since it scales rack force into wheel torque, it lands directly on force feedback,
	--and the 180T feeling odd through the wheel is the symptom that started this.
	--
	--It is genuinely an authored constant rather than something derivable: across the fleet
	--it correlates with STEER_RATIO at +0.136 and with STEER_LOCK at -0.002, so nothing on
	--the car predicts it. That leaves the fleet's own answer as the best available one.
	--
	--0.0022 rather than the fleet median of 0.0021, because THIS VALUE IS ONLY MEANINGFUL
	--ALONGSIDE FFMULT. The two multiply into the same force, so a median picked from cars
	--running some other gain would not transfer. Of the 37 cars running FFMULT between 1.8
	--and 2.2 - the band our own 2.0 sits in - the median is 0.00218. That they land within
	--a hair of the whole fleet is itself the useful result: there is no compensation going
	--on between the two, so this can move without touching FFMULT.
	out[#out + 1] = "LINEAR_STEER_ROD_RATIO=0.0022"
	out[#out + 1] = ""
	local fuel = FuelProperties(CarCalculator)

	out[#out + 1] = "; Tank size is set on the exporter page - Automation models neither capacity nor"
	out[#out + 1] = "; position. CONSUMPTION is not a convention - it follows the engine."
	out[#out + 1] = string.format("; Fuel: %s, %s, %.0f RON%s - %.3f kg/l, %.0f kJ/kg",
		fuel.name, fuel.typeName, fuel.octane, fuel.leaded and ", leaded" or "",
		fuel.density, fuel.energy)
	out[#out + 1] = "[FUEL]"

	--HOW FAST THE CAR DRINKS, WHICH IS NOT THE SAME ON EVERY CAR.
	--
	--This was a flat 0.0015 on everything. Across 107 stock cars the figure tracks POWER: a
	--median of 9.79e-06 per bhp, quartiles 6.6e-06 to 1.5e-05, and the trend is plain - a
	--126 bhp Alfa uses 0.0015, a 300 bhp Mustang 0.0036, a 495 bhp Corvette 0.0041. The old
	--constant was right for a 150 bhp car and wrong by nearly three times on a 420 bhp one,
	--which would have run three times too far on a tank.
	--
	--RESULTS.POWER IS IN KILOWATTS. The pedal car reads 1.288 for the 1.7 horsepower its
	--builder describes, which settles it - so it is converted before the ratio is applied.
	--Worth remembering for anything else ever derived from power.
	--
	--Note this is the fuel actually BURNED. fuel_cons.ini is a separate figure that only
	--tells the player how much to load, and the two come from different sources.
	--THIRST DOES NOT RISE IN PROPORTION TO POWER, and treating it as though it does made
	--powerful cars far too thirsty. Reported on an 874 bhp car that emptied a 50 litre tank in
	--four laps.
	--
	--Measured across 99 installed cars carrying both a CONSUMPTION and a bhp figure, with ours
	--excluded from the sample. The per-bhp rate falls steadily as cars get bigger:
	--
	--      0-200 bhp   n=20   1.73e-05 per bhp    median CONSUMPTION 0.0018
	--    200-350       n=25   1.20e-05                              0.0035
	--    350-500       n=18   8.28e-06                              0.0035
	--    500-700       n=26   7.03e-06                              0.0036
	--    700-2000      n=10   5.49e-06                              0.0055
	--
	--**Six times the power buys three times the fuel.** The right-hand column is the striking
	--one - it barely moves. The old constant, 9.79e-06, was the fleet's overall MEDIAN per bhp,
	--and a median over a sample full of small cars is not a rate that describes a big one: it
	--overstated an 874 bhp car by 1.6x.
	--
	--A least-squares fit on log-log over those medians gives the exponent below, and it tracks
	--the fleet within about ten per cent from 136 bhp to 804.
	local CONSUMPTION_SCALE = 1.4306e-04
	local CONSUMPTION_EXPONENT = 0.532
	local WATTS_PER_KW_TO_BHP = 1.341

	local powerKw = NumberOr(Sub(Sub(TrimInfo, "Results"), "Power"), 0)
	local consumption = 0.0015

	if powerKw > 0.01 then
		local bhp = powerKw * WATTS_PER_KW_TO_BHP

		consumption = CONSUMPTION_SCALE * bhp ^ CONSUMPTION_EXPONENT
	end

	--AND THEN WHAT IT IS BURNING, in two steps that answer two different questions.
	--
	--The fit above was made on a fleet running petrol, so it says how much PETROL this power
	--costs. A fuel carrying less energy per litre is used faster in proportion - E70 has 77% of
	--premium's energy per litre, so it goes 29% quicker - and then the real litres are converted
	--into AC's, which is where the mass comes from. See FuelProperties for both.
	consumption = consumption * fuel.energyScale * fuel.volumeScale

	if fuel.volumeScale < 0.999 or fuel.volumeScale > 1.001 then
		out[#out + 1] = string.format("; The tank below is in AC's litres of 0.75 kg, not this"
			.. " fuel's: %.3f of them per real litre, so the car carries the right MASS.",
			fuel.volumeScale)
	end

	--AN ELECTRIC CAR MUST NOT BURN ITS ENERGY STORE, BECAUSE FUEL IN AC HAS WEIGHT.
	--
	--This is the whole reason. Petrol is consumed and the car gets lighter as it goes - that is
	--modelled, and it is correct for petrol. A battery does not lose a gram as it discharges, so
	--a car that sheds mass down the straight is wrong in a way that touches every corner after
	--it, not just the fuel readout.
	--
	--AC OFFERS NO WAY TO SEPARATE THE TWO. There is no fuel-density key in the game: across 145
	--readable cars the only candidate is `[FUEL_EXT] KG_PER_LITER`, written by exactly two, and
	--it appears in neither acs.exe nor CSP's own binary - so there is no evidence it does
	--anything, and betting the car's mass on it would be inventing a format. Litres are mass,
	--and the only real lever is whether any are used.
	--
	--So the store is not drained. The car keeps one constant mass, which is the half worth
	--having: range is unlimited, but an electric car cannot be recharged mid-race in AC either
	--way, while mass is felt in every braking zone of every lap.
	--
	--NOT LITERALLY ZERO. The one car in the library that does this writes 1e-43 rather than 0,
	--which is worth copying - a zero in a field like this invites being read as "unset, use the
	--default", and the cost of avoiding that question is nothing.
	if CarIsElectric(CarCalculator) then
		consumption = 1e-12

		out[#out + 1] = "; ELECTRIC: the store is not consumed, so the car's mass never changes."
		out[#out + 1] = "; Fuel in AC has weight and a battery does not lose any as it"
		out[#out + 1] = "; discharges; AC has no way to say that, so nothing is burned."
	end

	--PRINTED WIDE ENOUGH TO SURVIVE. The electric value is deliberately tiny rather than zero,
	--and "%.6f" rounded it straight back to 0.000000 on the first car exported - the exact
	--literal this was written to avoid. A value chosen for what it is not must be FORMATTED so
	--it still is not that.
	if consumption < 0.000001 then
		out[#out + 1] = string.format("CONSUMPTION=%.14f", consumption)
	else
		out[#out + 1] = string.format("CONSUMPTION=%.6f", consumption)
	end
	--TOKENS: the tank size is typed on the exporter page, because Automation models neither
	--the capacity nor where the tank sits. The numbers after the bar are the fallback for a
	--DLL that did not fill them in, and are the flat pair this used to write.
	out[#out + 1] = "FUEL=@@GEO:FUEL_START|30@@"
	out[#out + 1] = "MAX_FUEL=@@GEO:FUEL_MAX|50@@"
	out[#out + 1] = ""
	--The DLL fills these in from the measured body: the tank sits just above the floor and
	--ahead of the rear axle. It cannot be worked out here, because neither the floor height
	--nor the real body length ever reaches this script. The numbers after the bar are what
	--gets used if the measurement is missing.
	out[#out + 1] = "[FUELTANK]"
	out[#out + 1] = "POSITION=0,@@GEO:TANK_Y|-0.1300@@,@@GEO:TANK_Z|-0.8000@@"
	out[#out + 1] = ""
	--Automation's ride height is in centimetres, and it is the height the car was designed
	--at. AC's MIN_HEIGHT is a different thing: the floor a setup is allowed to be lowered
	--to, well under the design height. Across 35 stock cars it runs -0.03 to 0.14 with a
	--median of 0.05, so 40 per cent of the design height clamped into that band keeps a
	--tall car and a slammed one both inside what AC expects. Taking three quarters of the
	--design height, as an earlier version did, put this car above every stock value.
	local rideHeight = NumberOr(Sub(Sub(TrimInfo, "SuspensionDetails"), "RideHeight"), 12) * 0.01
	--NO MIN_HEIGHT, AND NO [RULES] AT ALL.
	--
	--This used to write MIN_HEIGHT as 40% of Automation's RideHeight, and AC enforced it: the
	--setup screen refused any ride height below it and reported the car as too low. It was our
	--own invented rule, applied against our own cars, and it cost a very long hunt because the
	--number LOOKED like something AC had computed from the geometry.
	--
	--MIN_HEIGHT is a SERIES REGULATION - the floor a scrutineer allows - not a property of a
	--car. Sixty-eight of a hundred and three stock cars have no [RULES] section whatsoever, and
	--those that do mostly write 0, 0.01 or 0.05. A car exported from Automation is not entered
	--in any series, so it has no such floor.
	out[#out + 1] = ""

	--Where AC measures ride height from, relative to the CG. The floor sits the design
	--ride height off the ground and the CG sits h_cg above it, so the pickups go just
	--under the floor at each axle.
	local hCG = CentreOfGravityHeight(CarCalculator)
	local floorBelowCG = -(hCG - rideHeight)

	--Again the DLL supplies the measured floor; floorBelowCG is only the fallback, and it
	--leans on SuspensionDetails.RideHeight, which on the Bweb is 100 mm out.
	out[#out + 1] = "[RIDE]"
	out[#out + 1] = string.format("PICKUP_FRONT_HEIGHT=@@GEO:RIDE_PICKUP|%.4f@@", floorBelowCG)
	out[#out + 1] = string.format("PICKUP_REAR_HEIGHT=@@GEO:RIDE_PICKUP|%.4f@@", floorBelowCG)
	out[#out + 1] = ""
	out[#out + 1] = "; Conventions - Automation has nothing to say about pit work"
	out[#out + 1] = "[PIT_STOP]"
	out[#out + 1] = "TYRE_CHANGE_TIME_SEC=20"
	out[#out + 1] = "FUEL_LITER_TIME_SEC=0.2"
	out[#out + 1] = "BODY_REPAIR_TIME_SEC=20"
	out[#out + 1] = "ENGINE_REPAIR_TIME_SEC=2"
	out[#out + 1] = "SUSP_REPAIR_TIME_SEC=30"

	return JoinLines(out)
end


------------------------------------------------------------------------------------
-- suspensions.ini
------------------------------------------------------------------------------------

-- One wishbone corner, built to land the roll centre where Automation says it is.
--
-- AC derives camber gain, roll centre and bump steer from 3D pickup points. Automation
-- exposes none, because it does not simulate at that level, so the geometry here is
-- synthesised. What makes it more than an invention is GetCarParameters().h_rf and
-- .h_rr, the roll centre heights relative to the CG, which pin down the single thing
-- the geometry most affects.
--
-- Construction, working in the front view of one corner:
--   the contact patch is at (halfTrack, 0) and the wheel centre at (halfTrack, radius).
--   For the roll centre to land at height H on the centreline, the instant centre must
--   lie on the line from the contact patch through (0, H). Pick a distance for the
--   instant centre, place it on that line, then aim both wishbones at it. The inner
--   pivots are points along those two lines.
local function BuildWishboneCorner(halfTrack, wheelRadius, rollCentreHeight)
	-- Instant centre this far the other side of the centreline. Typical for a road car,
	-- and far enough out that the arms stay close to horizontal.
	local icX = -3.0
	local icZ = -rollCentreHeight / halfTrack * (icX - halfTrack)

	--WHERE THE STEERING AXIS MEETS THE GROUND, solved rather than assumed.
	--
	--These two were 0.08 and 0.03 inboard on every car ever exported, and the axis they drew
	--had a scrub radius of -40 to -25 mm. Measured across seventy stock double-wishbone front
	--axles, scrub runs -7 mm to +178 with a median of +49: every one of them at or above -7,
	--and all of ours below the stock minimum, on the far side of zero. Kingpin inclination was
	--out the same way, 14.74 degrees against a stock median of 9.09.
	--
	--Both are now solved from those two medians. The ball joints sit 0.09 above and 0.10 below
	--the wheel centre, so with the axis leaning by the kingpin angle over that 0.19 m, the
	--lower offset is whatever puts the axis through the target scrub point at ground level.
	--The WHEEL RADIUS enters because that is how far down the ground is - which is also what
	--stops this being one more number that is the same on a go-kart and a GT car.
	local KINGPIN_DEGREES = 9.09
	local SCRUB_RADIUS = 0.049

	local upperBallZ = wheelRadius + 0.09
	local lowerBallZ = wheelRadius - 0.10

	local ballSpan = upperBallZ - lowerBallZ
	local lean = ballSpan * math.tan(math.rad(KINGPIN_DEGREES))

	--How far along the axis, from the lower joint, the ground is
	local toGround = (-wheelRadius - (lowerBallZ - wheelRadius)) / ballSpan

	local lowerInboard = SCRUB_RADIUS - lean * toGround
	local upperInboard = lowerInboard + lean

	--A joint outside this is not an upright any more. Stock cars put WBTYRE X at 0.04 to 0.12,
	--and the old pair fell back to is inside that.
	if not (lowerInboard > 0.01 and upperInboard < 0.20) then
		lowerInboard, upperInboard = 0.03, 0.08
	end

	local upperBallX = halfTrack - upperInboard
	local lowerBallX = halfTrack - lowerInboard

	local upperInnerX = 0.22
	local lowerInnerX = 0.20

	--THE ROLL CENTRE AUTOMATION GIVES IS NOT A ROLL CENTRE. Measured across 105 stock front
	--and rear axles by intersecting their own wishbone lines, AC's fleet puts the roll centre
	--between -0.08 and +0.19 m, median +0.02 front and +0.10 rear. Every car this exporter has
	--ever written landed between +0.13 and +0.76 - a monster truck's rear roll centre came out
	--above its own wheel centres. Whatever h_rf and h_rr mean, it is not "metres below the CG".
	--
	--The construction is sound; only the input is wrong, and it is wrong in a way that shows up
	--in the ARMS. Aiming both wishbones at an instant centre that high tips them up towards the
	--car's middle: 6 to 44 degrees on our cars, against -12 to +10 across the whole stock fleet.
	--So the limit is applied there, where there is something real to measure it against, rather
	--than to the roll centre where there is not.
	--
	--This matters most on a strut. AC ignores the upper wishbone entirely when TYPE=STRUT, so
	--the upright hangs on the strut axis, the lower arm and the tie rod alone - and with the
	--arms tilted the tie rod tilted with them, until at full lock the linkage went over centre
	--and the wheel snapped to a physically impossible angle. Two cars did exactly that.
	--Five degrees, not the fleet's extreme of twelve. It has to be a limit the tie rod survives
	--too: run parallel to a lower arm at N degrees the rod is itself at N degrees, and the stock
	--strut cars never exceed 5.6. This sits at about the fleet's 90th percentile for arm angle,
	--so a roll centre Automation ever gets right would pass through it untouched.
	local ARM_LIMIT_DEGREES = 5.0
	local armLimit = math.tan(math.rad(ARM_LIMIT_DEGREES))

	--icX is the far side of the car, so (icX - lowerBallX) is negative: a HIGHER instant centre
	--is a more negative slope, which is the inner end riding up. Both bounds come from that.
	local reach = icX - lowerBallX
	local icZHigh = lowerBallZ - armLimit * reach
	local icZLow = lowerBallZ + armLimit * reach

	if icZ > icZHigh then
		icZ = icZHigh
	elseif icZ < icZLow then
		icZ = icZLow
	end

	local upperSlope = (icZ - upperBallZ) / (icX - upperBallX)
	local lowerSlope = (icZ - lowerBallZ) / (icX - lowerBallX)

	local upperInnerZ = upperBallZ + upperSlope * (upperInnerX - upperBallX)
	local lowerInnerZ = lowerBallZ + lowerSlope * (lowerInnerX - lowerBallX)

	-- AC measures EVERY suspension point from the wheel centre, not from the centreline -
	-- X inboard-positive, Y up from the wheel centre. The construction above works in
	-- centreline coordinates, so both axes are converted here.
	--
	-- Getting this wrong is not subtle. A first version emitted X in the centreline frame,
	-- which AC read as pickups 0.585 m outboard of the wheel centre instead of 0.08 m
	-- inboard. The resulting wishbone geometry was meaningless and the car threw itself
	-- off the track while stationary. Stock cars put WBTYRE X at 0.04-0.12 and WBCAR X at
	-- 0.37-0.62, which is the range these now land in.
	--Back out of the instant centre again, so the caller can say what the car actually got.
	local rollCentreUsed = icZ * halfTrack / (halfTrack - icX)

	return {
		rollCentreUsed = rollCentreUsed,
		upperTyreX = halfTrack - upperBallX,
		upperTyreY = upperBallZ - wheelRadius,
		lowerTyreX = halfTrack - lowerBallX,
		lowerTyreY = lowerBallZ - wheelRadius,
		upperCarX = halfTrack - upperInnerX,
		upperCarY = upperInnerZ - wheelRadius,
		lowerCarX = halfTrack - lowerInnerX,
		lowerCarY = lowerInnerZ - wheelRadius
	}
end


-- Automation gives one damping rate per axle; AC wants four numbers. Rebound is taken
-- as 1.5x bump with the Automation figure as their mean, and the fast values at half
-- the slow ones above the knee speed. That ratio is convention, not data, and is the
-- obvious thing to reach for if the car feels over- or under-damped.
-- The suspension rod length, in metres. suspensions.ini writes it as-is; setup.ini has
-- to convert it to tenths of a millimetre. Shared so the two cannot drift apart.
--
-- This is AC's ride-height adjuster - the same number the setup screen's Height sliders
-- drive - and 0.05 sits mid-range against the 0.001 to 0.07 the stock cars use.
--
-- It was briefly computed per axle as the static spring deflection, on the theory that the
-- car resting low in AC was the spring settling below the modelled height. That was the
-- wrong diagnosis: the car sits low in the CM SHOWROOM too, and the showroom runs no
-- physics at all, so nothing about spring rates or rod lengths can reach it. The real fault
-- was the ground datum, which the brake hub now measures. The computed values also crowded
-- the top of the stock range (0.067 front against a 0.07 ceiling), so a mid-range constant
-- is the better default and the setup screen still spans 0.030 to 0.080 for anyone who
-- wants to move it.
--ONE ANSWER, computed in BuildSuspensionsIni and read by BuildSetupIni, which runs after it.
--The setup range spans 100 mm either side of whatever is here, so even a stale value still
--contains the real one - the range MUST contain it or AC clamps the car to an end of the slider.
ROD_LENGTH_METRES = { FRONT = 0.05, REAR = 0.05 }


--THE ROD IS THE CAR'S OWN STATIC SAG, so the two cancel.
--
--MEASURED, not reasoned. AC's setup screen prints `Ride height (mm)` exactly, and the car's
--height is `radius - BASEY + ROD_LENGTH - sag`. `BASEY` is set to `radius - hCG`, which accounts
--for neither of the last two, so a flat 50 mm rod left every car `ROD_LENGTH - sag` too high.
--
--Three measurements pin it:
--  BASEY moved +50 mm on an installed car    -> ride height fell exactly 50 mm, so 1:1
--  the springs were halved                   -> the car fell 21.7/23.1 mm against 20.6/19.0
--                                               predicted, so the sag formula is good
--  the rod was set to the sag                -> 170.7 mm read against 170.6 predicted, and the
--                                               car looked right
--
--Setting the rod to the sag makes the two cancel and the car lands where the model puts it.
--
--THIS WAS TRIED BEFORE AND REVERTED, and the note that replaced it said spring rates cannot
--reach the showroom so the rod cannot be the fault. That was true of the fault being chased
--then - a ground-datum error, which the brake hub now measures. It is not true here: this fault
--appears ONLY on track and the showroom is correct, which is the opposite symptom.
--AND THE ROD HAS TO BE 1.11x THE SAG, NOT EQUAL TO IT.
--
--Measured on the Beret 1400 in AC's setup screen, 2026-09-12. The rod itself is exactly linear:
--lowering Height by 50 mm moved the car 49.4 mm at the front and 50.4 at the rear. The SAG is
--not quite - three independent readings put its effect on ride height at 1.11 per mm:
--
--    front, old export against new (rod +67.7, sag +67.6)     1.108
--    rear,  old export against new (rod +47.1, sag +47.1)     1.115
--    front, wheel rate 46.2 -> 27 N/mm on the old export      1.101
--
--Why AC adds that eleven per cent is not established - it is the same on the strut front and
--the wishbone rear, so it is not one linkage's motion ratio. What matters is that it is
--consistent, and a rod equal to the sag left the Beret 13 mm low at the front and 9 at the
--rear. Invisible while the springs were 2.31x too stiff and sags were a third the size.
local ROD_PER_SAG = 1.11

local function StaticSagMetres(cornerWeightN, hubMass, springRate)
	if not (springRate and springRate > 1000) then
		return 0.05
	end

	local sprungN = NumberOr(cornerWeightN, 0) - NumberOr(hubMass, 0) * 9.81

	if sprungN <= 0 then
		return 0.05
	end

	local sag = sprungN / springRate

	--A soft heavy car really can sag 100 mm and the rod should say so, but a figure past this
	--is a spring rate that has gone wrong rather than a car that squats a quarter of a metre.
	if sag > 0.25 then
		return 0.25
	end

	return sag
end


-- CASTER, in degrees, for the front steering axis.
--
-- Measured across 79 stock double-wishbone front axles: 4.44 at the lower quartile, 5.78 at the
-- median, 7.42 at the upper. Automation models none of it - its setup exposes Camber and no
-- caster at all - so the median stands in.
--
-- It is not cosmetic. Caster is what gives the steering MECHANICAL trail, and with none the only
-- self-aligning torque is pneumatic trail, which reverses once the tyre is past its peak. A car
-- built without it has a wheel that stops centring and then pulls the wrong way.
local FRONT_CASTER_DEGREES = 5.8


-- A STRUT RUNS MORE CASTER THAN A WISHBONE, and that is measured, not assumed. The figure
-- above comes from 79 double-wishbone axles; across 39 stock cars with TYPE=STRUT the front
-- axle reads 7.03 at the lower quartile, 7.64 at the median, 9.04 at the upper - with the
-- lowest of the 39 at 3.00, which is still nearly three times what this exporter was
-- producing. Applying the wishbone median to a strut was using the wrong population's
-- number; each type now gets its own.
local STRUT_CASTER_DEGREES = 7.6


-- Bump stops are stiff, but only a few times the spring - not a brick wall
local function BumpStopRate(springRate)
	local rate = NumberOr(springRate, 30000) * 5

	if rate < 30000 then
		rate = 30000
	elseif rate > 200000 then
		rate = 200000
	end

	return rate
end


-- OUR SOFT CARS CAME OUT UNDER-DAMPED, AND ONLY THE SOFT ONES.
--
-- Damping ratio against SPRING FREQUENCY, which is what separates a road car from a race car far
-- better than its name does. Stock fleet, 208 axles:
--
--     under 1.5 Hz   p25 0.59   median 0.72   p75 0.98      ours 0.32 - 0.42   FAR BELOW
--     1.5 to 2.0     p25 0.46   median 0.58   p75 0.69      ours 0.51 - 0.63   fine
--     2.0 to 2.8     p25 0.59   median 0.84   p75 0.99      ours 0.57 - 0.66   fine
--
-- Stock damping does NOT rise with stiffness. Ours does, steeply - 0.32 at 1.26 Hz climbing to
-- 0.66 at 2.26 - because Automation's damping rate scales with the spring rate, which makes the
-- RATIO scale with frequency. Real cars do not work that way, so soft cars came out floating.
--
-- A flat multiplier was the first attempt and it was wrong: it would have over-damped the stiff
-- cars that are already correct. Instead the LEVEL is set to reach a target damping ratio, while
-- Automation's own bump/rebound split and fast/slow shape are kept exactly as they are.
--
-- 0.67 is the stock median across the whole fleet, and it sits inside the interquartile range of
-- every frequency band above - which is what makes one number defensible here rather than three.
local TARGET_DAMPING_RATIO = 0.67


--Automation's own damping rate, split into bump and rebound. The LEVEL this produces is
--corrected later, per axle, in SuspensionAxle - see the note above.
local function DamperSplit(rate)
	local scaled = NumberOr(rate, 2500)

	local bump = scaled * 0.8
	local rebound = scaled * 1.2

	return bump, rebound, bump * 0.5, rebound * 0.5
end


--HOW MUCH ALL FOUR DAMPER NUMBERS ARE SCALED BY. Automation's figures give the shape; this
--puts the axle on a stock-typical damping ratio for its own spring and mass. Without it a soft
--car floats - see the note on TARGET_DAMPING_RATIO.
--
--At file scope because suspensions.ini writes the damper VALUES and setup.ini writes the RANGE
--that has to contain them. It did not, and the sliders came out pinned: a Longtail wrote
--DAMP_BUMP=2558 against a setup maximum of 2300, because the range was built from Automation's
--raw figure while the value went through both this scale and the bump/rebound split.
--AC'S SPRING_RATE IS A WHEEL RATE - AND SO IS AUTOMATION'S `SpringStiffness`. NOTHING TO
--CONVERT.
--
--A Camaro's own suspensions.ini says what AC wants, in the file, next to the number:
--
--    SPRING_RATE=70800   ; Wheel rate stifness in Nm. Do not use spring value but calculate
--                          wheel rate
--
--The open question was always what Automation gives. It looked like a spring rate, it is
--called `SpringStiffness`, and Automation exposes no motion ratio - so a constant was fitted:
--2.31, measured BY EYE across two cars as "what makes the ride height come out right".
--
--**AUTOMATION ANSWERS THIS ITSELF, EXACTLY, THREE TIMES OVER.** Its `RollTest` and `CaseA`
--blocks publish figures derived from the same stiffness, and every one of them treats it as
--the rate AT THE WHEEL, against the WHEEL's own sprung weight. On the Beret 1400, whose
--`SpringStiffness` is 20000 and whose `FrontWheelWeight` is 237.43446662787:
--
--    FrontSpringFrequency     1.4607074631422  =  sqrt(k/m) / 2pi
--    FrontCriticalDampingRate 4358.2975265842  =  2 * sqrt(k*m)
--    FrontEpsilon             0.3212263484676  =  FrontDampingRate 1400 / that critical rate
--
--All three reproduce to thirteen significant figures with NO ratio anywhere, and the spring
--frequency identity holds on both axles of every car exported so far. A motion ratio would
--have to appear in all three and it appears in none.
--
--SO THE 2.31 WAS MAKING EVERY CAR 2.31x TOO STIFF - a frequency 1.52x too high. The Beret is
--a 930 kg hatchback: Automation says 1.46 Hz, the exporter shipped it at 2.22, which is
--stiffer than a C8 Corvette. Against the installed cars that are actually road cars - BMW M3
--E92 at 1.42 Hz, Camaro SS at 1.49, C8 at 2.10 - Automation's own figures land exactly where
--they should and the multiplied ones do not.
--
--WHY IT SURVIVED SO LONG. Its original job was to fix the ride height, and that job no longer
--exists: the rod is now set to the sag, both are computed from THIS rate, and they cancel, so
--the car sits in the right place whatever this constant says. Once the ride height stopped
--depending on it, nothing was left checking it - and the fleet-median comparison that seemed
--to confirm it was against a library that is mostly race cars.
--
--Left as a named constant rather than deleted: this IS the place a real motion ratio would go
--if Automation ever exposes one, and one named 1.0 says "measured, and it is one" where a
--deleted line would only say nothing.
local WHEEL_RATE_OVER_SPRING = 1.0

--GLOBAL so the offline harness can reach it, the same reason GearboxKindOf is. The identity
--this has to satisfy is Automation's own published spring frequency, and test_springrate.py
--checks it against the real figures out of every car's dump - which it cannot do through
--BuildSuspensionsIni, since that wants an entire CarCalculator.
function WheelRate(springStiffness)
	return NumberOr(springStiffness, 30000) * WHEEL_RATE_OVER_SPRING
end


local function DamperScale(springRate, cornerWeightN, bump, rebound)
	if not (springRate and springRate > 1000 and cornerWeightN and cornerWeightN > 0
		and bump and rebound) then
		return 1.0
	end

	local cornerMass = cornerWeightN / 9.81
	local critical = 2 * math.sqrt(springRate * cornerMass)
	local have = (bump + rebound) * 0.5

	if not (have > 1 and critical > 1) then
		return 1.0
	end

	local scale = TARGET_DAMPING_RATIO * critical / have

	--A correction this large means an input we do not understand, and Automation's own figure
	--is the safer thing to fall back on
	if scale < 0.4 or scale > 4.0 then
		return 1.0
	end

	return scale
end


--WHAT THE DAMPERS ARE SIZED FROM, for both axles - read ONCE, by suspensions.ini and setup.ini
--alike, so the slider cannot centre on a damper the car was not written with.
--
--They used to read it separately and agreed only while CachedSuspension.CaseA was present. Take
--it away and they parted two ways:
--
--  * the RATE. suspensions.ini went straight to an invented 2500, while setup.ini first tried
--    SuspensionDetails.*.DamperStiffness - Automation's own figure, the same number CaseA reports
--    (1400 against 1400 on the Beret). Both now use it before inventing anything. This one is
--    consistency more than a fix: DamperScale rescales to a target damping ratio and the rate
--    cancels out of that, so either rate writes the same damper unless the scale gives up.
--  * the CORNER WEIGHT. suspensions.ini split the car's mass; setup.ini used 0, which makes
--    DamperScale give up and return 1.0. So the car was scaled to its damping ratio and its
--    slider was not.
--
--SPRUNG WEIGHT, and that is Automation's own meaning, measured rather than assumed. CaseA's four
--WheelWeights sum to its TotalWeight, 786.5 kg on the Beret 1400 - a 940 kg car. The difference is
--its unsprung mass: CaseA's own unsprung-to-sprung ratios give 39.0 kg a front corner and 35.5 a
--rear, 148.8 kg in all, and sprung plus that is 935.3 kg, within half a per cent. So critical
--damping, 2*sqrt(k*m), was already using the sprung mass it should, and the fallback below now
--means the same thing by subtracting the hubs. (A note that used to sit where CaseA is read said
--splitting the mass "ignored unsprung mass" - it is the other way round, since the total mass
--includes it - and that note sent a review looking for a bug that was not there.)
--
--The corner weight goes nowhere else: the static sag works from the total mass and subtracts the
--hubs itself, in StaticSagMetres.
local function DamperInputs(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local details = Sub(TrimInfo, "SuspensionDetails")
	local caseA = Sub(Sub(TrimInfo, "CachedSuspension"), "CaseA")

	local function Rate(axle)
		return NumberOr(Sub(caseA, axle .. "DampingRate"),
			NumberOr(Sub(Sub(details, axle), "DamperStiffness"), 2500))
	end

	local frontN = NumberOr(Sub(caseA, "FrontWheelWeight"), 0) * 9.81
	local rearN = NumberOr(Sub(caseA, "RearWheelWeight"), 0) * 9.81

	if not (frontN > 100) or not (rearN > 100) then
		--The same distribution BuildSuspensionsIni writes as CG_LOCATION
		local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
		local dynamicCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)
		local wheelbase = NumberOr(Sub(carParameters, "length"), 2.5)
		local lF = NumberOr(Sub(dynamicCG, "l_f"), wheelbase * 0.5)
		local frontFraction = (wheelbase - lF) / wheelbase

		if not (frontFraction > 0.1 and frontFraction < 0.9) then
			frontFraction = 0.5
		end

		local cg = Sub(TrimInfo, "CachedCG")
		local vectors = Sub(cg, "AllVectors")
		local totalMassKg = NumberOr(Sub(cg, "TotalMass"),
			NumberOr(Sub(Sub(TrimInfo, "Results"), "Weight"), 1000))
		local frontHub = NumberOr(Sub(Sub(vectors, "FrontUnsprung"), "Mass"), 60) * 0.5
		local rearHub = NumberOr(Sub(Sub(vectors, "RearUnsprung"), "Mass"), 60) * 0.5

		local frontKg = totalMassKg * frontFraction * 0.5 - frontHub
		local rearKg = totalMassKg * (1 - frontFraction) * 0.5 - rearHub

		--Never zero or below: DamperScale would give up, which is the disagreement this removes
		frontN = math.max(frontKg, totalMassKg * 0.05) * 9.81
		rearN = math.max(rearKg, totalMassKg * 0.05) * 9.81
	end

	return {
		frontRate = Rate("Front"),
		rearRate = Rate("Rear"),
		frontN = frontN,
		rearN = rearN,
	}
end


--WHICH OF AC'S THREE SUSPENSION MODELS THIS AXLE IS.
--
--Every axle of every car was written as DWB. Six of eleven cars tested have a rear that is not
--a double wishbone at all, and two of those are SOLID AXLES being simulated as independent
--suspension - which is not a subtle difference in how a car behaves.
--
--Automation names eight types; AC models three. The mapping is only interesting at the ends:
--a solid axle is AXLE, a MacPherson strut is STRUT, and everything else is closer to a double
--wishbone than to either. Multilink, pushrod, semi-trailing-arm and torsion are all independent
--with a wishbone-like motion, and AC has nothing nearer for them.
--
--The AXLE block is a SUBSET of the DWB one - same keys, and 85% of the stock fleet's AXLE
--sections still carry leftover wishbone points, so writing them costs nothing and AC ignores
--them. Only this line differs.
--THE LINKS THAT HOLD A SOLID AXLE TO THE CAR.
--
--Mandatory whenever an axle is TYPE=AXLE: all 20 such cars in the fleet carry this section, and
--without it the axle has nothing locating it and flies about its own centre. That was three
--wasted experiments - the keys inside [REAR] are identical to a wishbone's, so the section that
--was missing was somewhere else entirely.
--
--A FOUR LINK AXLE. Two lower trailing links and two upper, each running forward from the axle
--to the chassis. Measured across the fleet's own examples:
--
--    LINK_COUNT        4 (a few use 5)
--    ATTACH_REL_POS    0.598 to 0.78, median 0.70
--    TORQUE_REACTION   median -0.2
--    LEAF_SPRING_LAT_K 0 on coil axles, 350k to 850k on leaf
--    link half-width   0.377 of the rear track
--    link length       car end about 0.48 m forward of the axle, axle end at 0
--
--Automation tells us coil from leaf - SolAxCoil against SolAxLeaf - so the lateral stiffness is
--the one value here that is read rather than assumed.
-- EVERY NUMBER HERE THAT DEPENDS ON THE TRACK IS BUILT FROM THE WRONG ONE.
--
-- Automation's FrontTrackWidth is the chassis figure; the real wheel plane comes from the
-- tyre matrices and includes offset and dish. TRACK= has followed the measured plane since
-- 2026-08-27, but everything below is still laid out around Automation's - 1.30 against a
-- real 1.402 on a hot hatch, 1.49 against 2.34 on a lifted truck. The wheel-side points are
-- unharmed, being offsets from the wheel itself, but the chassis pivots land outboard of
-- their design and anything sized as a fraction of track comes out too small.
--
-- The measurement cannot reach this script - it happens after the script has run - so the
-- correction travels the other way, as a token the C++ fills in. Each value says how much of
-- the half-track delta it wants: a pivot fixed relative to the centreline takes all of it, a
-- point at a fraction of half track takes that fraction, and the sign carries the side of the
-- car. A car whose wheel planes were never measured gets the value unchanged.
local function SuspX(label, value, coefficient)
	return string.format("@@GEO:SUSPX_%s|%.4f|%.4f@@", label, value, coefficient or 1.0)
end


local function WriteAxleLinks(out, label, name, track)
	local halfWidth = track * 0.377

	--halfWidth is 0.377 of the TRACK, and the delta is half a track, so a link that sits at
	--one halfWidth moves by twice that fraction of it.
	local LINK_COEFFICIENT = 0.754

	--A link cannot be wider than the axle it mounts to
	if halfWidth > track * 0.5 then
		halfWidth = track * 0.5
	end

	local LINK_LENGTH = 0.48
	local LOWER_Y = -0.09
	local UPPER_Y = 0.06

	local isLeaf = string.find(tostring(name), "Leaf", 1, true) ~= nil

	out[#out + 1] = ""
	out[#out + 1] = "[AXLE]"
	out[#out + 1] = "LINK_COUNT=4"

	--THE UPPER PAIR MUST CONVERGE, or nothing locates the axle sideways.
	--
	--A first version ran all four links parallel. The axle then stopped rotating - the links
	--do that much - but still slid front to back and side to side, because four parallel links
	--constrain no lateral motion at all. The fleet's own answer is a triangulated four link:
	--the lower pair stays parallel, and the upper pair runs from the chassis IN to a single
	--point on the axle, forming a triangle that cannot move sideways. cat_r500_13 does exactly
	--this - upper links at +/-0.425 on the car and 0.0 on the axle.
	--
	--J0 and J1 are the lower pair, J2 and J3 the upper. Both ends are measured from the axle
	--centre, with +z forward.
	local links = {
		{ 0, LOWER_Y,  1, false },
		{ 1, LOWER_Y, -1, false },
		{ 2, UPPER_Y,  1, true },
		{ 3, UPPER_Y, -1, true }
	}

	for i = 1, #links do
		local index = links[i][1]
		local y = links[i][2]
		local side = links[i][3]
		local converge = links[i][4]

		--the upper pair sits a little narrower on the chassis, as the fleet's do
		local carTaper = converge and 0.83 or 1.0
		local carX = halfWidth * side * carTaper
		local axleX = converge and 0.0 or (halfWidth * side)

		local carShift = LINK_COEFFICIENT * side * carTaper
		local axleShift = converge and 0.0 or (LINK_COEFFICIENT * side)

		out[#out + 1] = string.format("J%d_CAR=%s, %.4f, %.4f",
			index, SuspX(label, carX, carShift), y, LINK_LENGTH)
		out[#out + 1] = string.format("J%d_AXLE=%s, %.4f, 0.0000",
			index, SuspX(label, axleX, axleShift), y)
	end

	out[#out + 1] = string.format("LEAF_SPRING_LAT_K=%d", isLeaf and 500000 or 0)
	out[#out + 1] = "ATTACH_REL_POS=0.7000"
	out[#out + 1] = "TORQUE_REACTION=-0.2000"
	out[#out + 1] = ""
end


local function SuspensionType(name)
	local text = tostring(name)

	--SOLID AXLES ARE STILL WRITTEN AS DWB, AND THIS IS WHY.
	--
	--Mapping them to AC's AXLE made the car UNDRIVEABLE: the rear axle flew around a centre
	--point and the car could not be driven at all. Reverted immediately.
	--
	--The keys are not the problem - AXLE takes the same set as DWB and no axle-specific
	--location keys exist anywhere in the fleet. The suspect is the wishbone points we leave
	--in. 17 of 20 stock AXLE sections carry them, so AC tolerates them in general, but ours
	--are GENERATED FOR A DOUBLE WISHBONE and may describe an axle that cannot be located.
	--Three stock AXLE sections omit them entirely, which is the shape of the next experiment.
	--
	--THE ANSWER WAS A MISSING SECTION. TYPE=AXLE needs an [AXLE] block defining the links
	--that locate the axle - all 20 cars in the fleet that use the type have one, and without
	--it the axle is an unconstrained rigid body, which is precisely what it looked like.
	--
	--The section audit missed it because it filtered on "what fraction of the fleet has this"
	--at 50%, and only 20 of 108 cars have an axle at all - so a section that is MANDATORY when
	--the feature is used looked identical to one that is merely rare. See WriteAxleLinks.
	if string.find(text, "SolAx", 1, true) then
		return "AXLE"
	end

	if string.find(text, "MacPher", 1, true) then
		return "STRUT"
	end

	return "DWB"
end


--A TORSION BEAM TIES THE TWO WHEELS TOGETHER IN ROLL, AND NOTHING ELSE HERE SAYS SO.
--
--Every non-axle type above is written as an INDEPENDENT suspension, which for multilink,
--pushrod and semi-trailing-arm is fair. A twist beam is not independent: the beam itself
--twists, so lifting one wheel drags the other with it. Written as DWB that coupling simply
--does not exist, and the car rolls on its springs alone at the back.
--
--AC has no torsion-beam type and no "coupled axle" flag. What it does have is [ARB], which is
--exactly a roll-only spring across the axle - the same thing the beam is. So the beam is added
--there, on top of whatever bar Automation reports.
--
--ADDED, NOT SUBSTITUTED, and that is a deliberate reading of the API: Automation models sway
--bars as their own component (`TrimInfo.SwayBars`, with its own Passive/Active name and
--WeightPerStiffness), so `SuspensionDetails.*.ARBStiffness` is the BAR. The beam is not in it,
--and the two act in parallel on the real car.
--
--WHERE 0.096 COMES FROM. The beam is worth about one ordinary rear anti-roll bar. Measured
--across the 121 readable cars that carry both numbers, `ARB_REAR` divided by the roll stiffness
--the rear springs alone provide (0.5 * k * track^2) has a median of **0.096**. Two checks on
--using that for the beam:
--
--  * `citroen_c4_thp_150` sits exactly on that median at 0.096 - and the real C4 has NO separate
--    rear bar, so the figure that modder wrote IS the beam, expressed as a bar. That is the same
--    substitution being made here, arrived at independently.
--  * `suzuki_liana_FIX`, also a twist beam, writes ARB_REAR=0 - the same gap this fixes.
--
--So the fleet does not encode beams as such, and there is nothing better to measure. The number
--is an ENGINEERING ESTIMATE anchored to a measured median, not a measurement of a beam, and it
--is the one figure here worth revisiting if a twist-beam car ever feels too stiff at the back.
--Real beams vary by a factor of several; Automation reports nothing that would tell them apart.
local TORSION_BEAM_ARB_FRACTION = 0.096

--WHAT AUTOMATION'S ARBStiffness IS, AND WHY IT CANNOT BE WRITTEN STRAIGHT INTO [ARB].
--
--It is the twist rate of THE BAR, in Nm per radian - a property of a piece of steel. AC's
--[ARB] wants the bar's contribution to the car's ROLL stiffness, which also needs the geometry
--the bar is installed with. Writing one into the other left our cars with bars carrying 2% of
--their roll stiffness against 25% across 118 readable AC cars: the springs were doing the bars'
--work, roll BALANCE was set by the spring split alone, and the ARB sliders moved a number that
--did almost nothing.
--
--TWO INDEPENDENT CONFIRMATIONS that it is a bar twist rate, neither of them guesswork:
--
--  * Camshaft's own BeamNG exporter says so in as many words - "the twist rate of the bar in
--    nm/rad, with Automation always using a 0.15m arm".
--  * The dump settles the scale: `ARBStiffness` is exactly `ARBFraction * 10000`, and
--    `SwayBars.WeightPerStiffness` is 10, so a full-stiffness bar weighs 10 kg. A 10 kg steel
--    anti-roll bar really does twist at something like 7000-10000 Nm/rad. The number is
--    physically calibrated as a bar; it is only the installation that is missing.
--
--THE CONVERSION IS TEXTBOOK. Links at b from the centreline, arms of length a. Rolling by phi
--moves each link b*phi, each arm turns by b*phi/a, so the bar twists by twice that. The torque
--it resists with is C times the twist, the force at each arm end is that over a, and the moment
--about the car is that force times b on each side:
--
--    K_roll = 4 * C * b^2 / a^2
--
--THE ARM IS THE ONE THING AUTOMATION DOES NOT EXPORT, so it is set here. 0.15 m, the figure in
--the BeamNG exporter, is not usable: it makes every bar enormous (1.36 of spring roll stiffness
--fleet-wide, one car at 443991 Nm/rad where no AC car exceeds 24200, and a roll gradient of
--0.66 deg/g, stiffer than an F1 car). It describes where their jbeam attaches, not a lever.
--
--0.35 m IS CALIBRATED, AND TWO SEPARATE FLEET FIGURES AGREE ON IT. Swept against the 118
--readable AC cars, it puts our bars at 0.250 of spring roll stiffness against the fleet's
--0.252, and our implied body roll at 1.25 deg/g against the fleet's 1.28. Nothing was fitted
--to the second; it simply follows. It is also where real anti-roll bar arms are, 0.2 to 0.35 m,
--which is the check that matters most - a calibration landing outside the physical range would
--mean the model was wrong rather than the constant.
--
--IF CARS COME OUT TOO STIFF IN ROLL, THIS IS THE ONE NUMBER TO MOVE, and it moves everything
--with it: a longer arm is a softer bar, by the square.
local ARB_ARM_LENGTH = 0.35

--How far inboard of the wheel the drop link sits, so the bar acts on b = track/2 - this.
--Automation's own figure, from the same BeamNG exporter comments, "to account for tyre".
local ARB_LINK_INSET = 0.15

--The ARB stiffness to WRITE for an axle: Automation's bar, plus the beam if there is one.
--Returns the total and the beam's own share, the second only so the callers can report it.
--
--Takes CarCalculator and does every lookup itself, because it has two callers - suspensions.ini
--and the setup.ini slider range - and those must not be able to disagree. A slider built around
--the bar alone would open off-centre from the value the car actually runs.
--
--Exposed on CACExporter rather than kept local so tools/test_torsionbeam.py can reach it,
--the same reason ToeOut is.
function CACExporter.AxleARB(CarCalculator, axle)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local setup = Sub(Sub(TrimInfo, "SuspensionDetails"), axle)
	local twistRate = NumberOr(Sub(setup, "ARBStiffness"), 0)

	local params = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local track = Sub(params, axle .. "TrackWidth")

	--The track only sets where the links sit, so a car that reports none still converts
	--sensibly against a typical one. Writing the raw twist rate instead would be the unit
	--error itself, which is worse than assuming a width.
	local barTrack = NumberOr(track, 1.4)
	local b = barTrack * 0.5 - ARB_LINK_INSET

	local bar = 0

	--A SINGLE-WHEEL AXLE CANNOT HAVE AN ANTI-ROLL BAR, and b goes negative to say so. The
	--three-wheeler reports a rear track of 0.028 m, two coincident wheels, and was being given
	--an 1800 Nm bar across an axle with nothing to connect it to. Same trap as the collider.
	if twistRate > 0 and b > 0 then
		bar = 4 * twistRate * b * b / (ARB_ARM_LENGTH * ARB_ARM_LENGTH)
	end

	local platform = Sub(Sub(CarCalculator, "CarInfo"), "PlatformInfo")
	local name = Sub(Sub(platform, axle .. "Suspension"), "Name")

	if string.find(tostring(name), "Torsion", 1, true) == nil then
		return bar, 0, twistRate
	end

	local stiffness = Sub(setup, "SpringStiffness")

	--BOTH FIGURES HAVE TO BE REAL ONES. WheelRate falls back to 30000 and the track lookup to
	--1.4, and a beam sized off those is a stiffness invented for a car we know nothing about -
	--it came out at 2822 Nm from no data at all, which is larger than most cars' actual bars.
	--A car missing either figure keeps the bar Automation gave it and gets no beam.
	if type(stiffness) ~= "number" or stiffness <= 0
		or type(track) ~= "number" or track <= 0 then
		return bar, 0, twistRate
	end

	local rate = WheelRate(stiffness)

	--0.5 * k * track^2 is the roll stiffness the springs on this axle already provide, in Nm
	--per radian. The beam is a fraction of that, in the same units [ARB] is written in.
	local beam = TORSION_BEAM_ARB_FRACTION * 0.5 * rate * track * track

	return bar + beam, beam, twistRate
end


--THE ANTI-ROLL BAR AS A TOKEN, because the track the script sizes it from is the WRONG ONE.
--
--Everything above is built on `GetCarParameters().*TrackWidth`, which is what Automation
--REPORTS. The exporter measures the hubs and gets something else: 51 mm out on a hot hatch,
--425 mm on a lifted truck, and on the three-wheeler Automation says 1.32 m for two coincident
--rear wheels that actually measure 0.061 m apart. The bar goes as the SQUARE of that, so the
--three-wheeler was handed a 15392 Nm rear bar across an axle with nothing to connect it to.
--
--A measurement made in the DLL cannot reach a script that has already run, so the script sends
--the FORMULA instead of the answer, exactly as TYRE_FIT does for the tyre radius. Every
--constant travels inside the token, so there is still only one copy of the rule.
--
--    @@GEO:ARB_<axle>|<fallback>|<twist>|<beam>|<arm>|<inset>|<multiplier>|<step>@@
--
--The fallback is the script's own answer at Automation's track, so a car with no measured hub
--writes exactly what it wrote before. The multiplier and step are what let one token serve the
--written value and both ends of the setup slider: a slider range built from the script's number
--while the car ran the DLL's would open off-centre, which is the trap toe fell into. A negative
--step rounds down, positive rounds up, zero writes the number as it is.
local function ArbToken(axle, value, twistRate, beam, multiplier, step)
	return string.format("@@GEO:ARB_%s|%.4f|%.4f|%.4f|%.4f|%.4f|%.4f|%.0f@@",
		string.upper(axle), value, twistRate, beam,
		ARB_ARM_LENGTH, ARB_LINK_INSET, multiplier, step)
end


--NO STATIC SAG COMPENSATION. THE CAR DOES NOT NEED RAISING, AND THIS RECORDS WHY.
--
--The exporter used to add a predicted static sag - first to BASEY, later to ROD_LENGTH - on
--the premise that Automation's hCG describes a car already sitting on its springs while AC
--settles the car down from whatever position it is given.
--
--THAT PREMISE IS WRONG. BASEY is itself an at-rest figure: the modding docs describe it as the
--distance from the CG to the wheel CENTRE, and AC's equilibrium with BASEY = -(hCG - radius)
--already puts the body at hCG - which is exactly where GRAPHICS_OFFSET=-hCG puts the mesh. The
--two agree with no correction at all, so every millimetre of sag added was lifting the car off
--its own showroom height.
--
--MEASURED, on a car whose showroom pose was confirmed correct: the exporter was adding 42.3 mm
--to that car's rod, and shifting the rod by exactly -42.3 mm made the sim match the showroom.
--Not approximately - the number the exporter had added.
--
--Two things measured along the way stay true and are worth not re-deriving:
--
--    ROD_LENGTH is 1:1 with ride height. 40.0 mm of rod moved the car 38.7 mm.
--    AC really does settle 1.41x more than sprung load over wheel rate predicts.
--
--Neither matters here, because the settling is already accounted for by BASEY. They matter if
--anyone ever needs to move the ride height deliberately - and ROD_LENGTH is the parameter for
--that, which is what AC's own setup screen adjusts.


local function SuspensionAxle(out, label, corner, opts)
	out[#out + 1] = ""
	out[#out + 1] = "[" .. label .. "]"
	--WHAT AUTOMATION CALLED IT, AND WHAT IT BECAME, written into the file itself.
	--
	--The lookup that feeds this failed silently once already - it was defined in the wrong
	--function, so it resolved to nil and every axle quietly fell back to DWB, which is exactly
	--what the bug looked like in the first place. A nil name would print here as "nil" instead
	--of hiding.
	out[#out + 1] = "; automation: " .. tostring(opts.suspensionName)
	out[#out + 1] = "TYPE=" .. (opts.suspensionType or "DWB")
	--A TOKEN, because the DLL has to level the physics against the body's rotation and only
	--it knows the measured tyre radii. The value here is the fallback and stays the answer
	--whenever no correction is available - see ResolvePlainTokens.
	out[#out + 1] = string.format("BASEY=@@GEO:BASEY_%s|%.4f@@", label, opts.baseY)
	--A TOKEN, not a number, because the exporter can MEASURE this and Automation's own
	--figure disagrees with its own geometry.
	--
	--On the test car Automation reported a rear track of 1.2700 while both brake hubs sat at
	--the same lateral position to within a millimetre, putting the rear wheels 5.8 cm wider
	--than that. The graphics were moved onto the hubs and the arch gap then matched
	--Automation's own render, so the hubs are the ones telling the truth.
	--
	--Physics and graphics must agree in any case: AC steers and loads the wheel where TRACK
	--says, and draws it where the model says, so a mismatch leaves the contact patch inboard
	--of the visible tyre. The fallback is Automation's figure, for a car where no hub was
	--found.
	out[#out + 1] = "TRACK=" .. opts.trackText
	out[#out + 1] = string.format("ROD_LENGTH=%.4f", opts.rodLength or 0.05)
	out[#out + 1] = string.format("HUB_MASS=%.1f", opts.hubMass)
	--How far the rim sits out from the hub. Automation gives a wheel offset in mm.
	out[#out + 1] = string.format("RIM_OFFSET=%.4f", opts.rimOffset)
	out[#out + 1] = ""
	--A STRUT NEEDS ITS OWN TWO POINTS, or AC has no top mount for it. Written for every axle
	--because a strut section keeps the wishbone keys too - 49 of 51 in the fleet carry both
	--sets - and AC reads whichever pair its TYPE calls for.
	--
	--WITHOUT THESE, A STRUT CAR HANGS AC AT 99% CPU. The geometry is degenerate and the solver
	--never converges. Exactly the same trap as [AXLE]: the type was accepted, so it looked
	--safe, but it wanted data we were not writing.
	--
	--Calibrated off those 49 axles, as fractions of the half track and metres:
	--
	--    STRUT_CAR   x 0.157-0.330 of half track (median 0.222), y 0.12-0.50 (median 0.39)
	--    STRUT_TYRE  x 0.016-0.189 (median 0.111),               y -0.15-0.00 (median -0.05)
	--
	--The top mount sits inboard and high on the tower; the bottom is on the upright, just
	--below the wheel centre. z is near zero on both - a strut leans in front view, not in side
	--view, and the caster already lives in the wishbone points.
	--THE REAL HALF TRACK, which is the wheel's own distance from the centreline.
	--
	--This was the midpoint between the two CHASSIS-side wishbone pivots, named halfTrack and
	--used as though it were one. On a pedal car that is 0.155 m against a true half track of
	--0.389, so the strut was planted at a quarter of the distance it should be - both ends
	--huddled by the centreline while the wheel sat 389 mm outboard. A strut that does not
	--reach its own upright is degenerate, and both MacPherson cars flopped.
	local halfTrack = (opts.trackMetres or 1.5) * 0.5
	local wheelRadius = opts.wheelRadius or 0.31
	local isStrut = opts.suspensionType == "STRUT"

	--CASTER, WORKED OUT UP HERE because a strut needs it while placing its top mount, which
	--happens further down than the wishbone points do.
	local casterDegrees = opts.casterDegrees or 0

	--Struts take the strut population's median rather than the wishbone one's
	if isStrut and casterDegrees ~= 0 then
		casterDegrees = STRUT_CASTER_DEGREES
	end

	local casterLean = 0.0

	if casterDegrees ~= 0 then
		local span = corner.upperTyreY - corner.lowerTyreY

		if span > 0.01 then
			casterLean = span * math.tan(math.rad(casterDegrees)) * 0.5
		end
	end

	do
		--SCALED OFF THE WHEEL, not fixed metres. 0.39 m is the fleet median and is right for
		--a normal car, but it is more than twice the wheel radius of a pedal car - a strut
		--taller than the wheel it stands on. Against a typical 0.31 m radius the median is
		--about 1.25x, so that ratio carries it to cars at both extremes.
		local strutTop = wheelRadius * 1.25
		local strutBottom = wheelRadius * -0.16

		--THE TOP OF THE STRUT LEANS BACK, and this was a literal 0.0000 - which is what made
		--every strut car steer oddly.
		--
		--On a strut the steering axis is not the wishbone pair; it runs from the lower ball
		--joint all the way up to STRUT_CAR. The caster lean WAS being applied, but only to
		--WBTYRE_BOTTOM, and a strut top is four to five times further from the wheel centre
		--than an upper wishbone is - so the same offset spread over that height came out as
		--almost no angle at all. Measured on the 180T: 9.6 mm of lean over 487 mm of strut,
		--giving 1.13 degrees where the wishbone cars all got 5.77.
		--
		--That is below the lowest of 39 stock strut cars (3.00) and a seventh of their
		--median. Caster is what gives the steering mechanical trail, so a strut car had
		--almost none: the wheel barely centred itself and what force there was came from
		--pneumatic trail alone, which reverses once the tyre is past its peak. Hence a
		--front end that drives acceptably and feels wrong.
		--
		--Placed so the axis through WBTYRE_BOTTOM makes exactly the intended angle over the
		--strut's own height, which is the only thing that matters here - the geometry below
		--is untouched.
		local strutCasterZ = 0.0

		if casterDegrees ~= 0 then
			strutCasterZ = casterLean
				- (strutTop - corner.lowerTyreY) * math.tan(math.rad(casterDegrees))
		end

		--0.222 of half track, so it takes 0.222 of the delta. STRUT_TYRE is left alone: it
		--is an offset from the WHEEL, and shifting it would lean the steering axis over.
		out[#out + 1] = string.format("STRUT_CAR=%s, %.4f, %.4f",
			SuspX(label, halfTrack * 0.222, 0.222), strutTop, strutCasterZ)
		out[#out + 1] = string.format("STRUT_TYRE=%.4f, %.4f, 0.0000",
			halfTrack * 0.111, strutBottom)
	end

	--The chassis pivots are placed a FIXED distance from the car's centreline, so they take
	--the whole delta. Their wheel-side partners do not move: the arm keeps its length and
	--the whole linkage simply ends up where the wheel actually is.
	local upperCar = SuspX(label, corner.upperCarX)
	local lowerCar = SuspX(label, corner.lowerCarX)

	out[#out + 1] = string.format("WBCAR_TOP_FRONT=%s, %.4f, 0.1000", upperCar, corner.upperCarY)
	out[#out + 1] = string.format("WBCAR_TOP_REAR=%s, %.4f, -0.1000", upperCar, corner.upperCarY)
	out[#out + 1] = string.format("WBCAR_BOTTOM_FRONT=%s, %.4f, 0.1200", lowerCar, corner.lowerCarY)
	out[#out + 1] = string.format("WBCAR_BOTTOM_REAR=%s, %.4f, -0.1200", lowerCar, corner.lowerCarY)
	--THE STEERING AXIS LEANS BACK. Both of these used to have a literal 0.0000 here, which is
	--an axis standing straight up in side view and therefore no mechanical trail at all.
	--
	--+z is forward in this file - WBCAR_TOP_FRONT is +0.1 and _REAR is -0.1 - so positive
	--caster puts the TOP of the axis behind the bottom. The lean is split either side of the
	--wheel centre so the axis still passes through it and nothing else about the corner moves.
	--
	--`casterLean` is computed at the top of this function now, because the strut top mount
	--needs it before this point. One value, used by both, so a strut and a wishbone can
	--never disagree about how far back the axis leans.
	out[#out + 1] = string.format("WBTYRE_TOP=%.4f, %.4f, %.4f",
		corner.upperTyreX, corner.upperTyreY, -casterLean)
	out[#out + 1] = string.format("WBTYRE_BOTTOM=%.4f, %.4f, %.4f",
		corner.lowerTyreX, corner.lowerTyreY, casterLean)
	--THE TIE ROD HAS TO SWEEP THE SAME ARC AS THE WISHBONES, or the wheel steers itself as
	--the suspension moves. That is bump steer, and it is what made these cars impossible to
	--drive in a straight line: every bump steered the car, the driver corrected, the correction
	--transferred weight, and the weight transfer steered it again.
	--
	--The condition is that both ends sit on the lines joining the corresponding wishbone
	--pivots, at the SAME fractional height. These used to be the lower wishbone's own points
	--nudged by fixed amounts, which put the outer end 0.263 of the way up its line and the
	--inner end 0.317 of the way up its own, each about 13 mm off the line entirely. That
	--mismatch was the toe change.
	--
	--One fraction, used at both ends. A quarter of the way up keeps the rack low, as on a real
	--car. Only x and y are placed this way: both ends stay at z = 0.15, which is what gives the
	--steering its moment arm, and it costs nothing here because a tie rod in a plane of
	--constant z matches arcs that are themselves in x-y.
	local STEER_FRACTION = 0.25

	local steerCarX = corner.lowerCarX + (corner.upperCarX - corner.lowerCarX) * STEER_FRACTION
	local steerCarY = corner.lowerCarY + (corner.upperCarY - corner.lowerCarY) * STEER_FRACTION

	local steerTyreX = corner.lowerTyreX + (corner.upperTyreX - corner.lowerTyreX) * STEER_FRACTION
	local steerTyreY = corner.lowerTyreY + (corner.upperTyreY - corner.lowerTyreY) * STEER_FRACTION

	--A STRUT HAS NO UPPER WISHBONE, so there is no second line to interpolate between and the
	--rule above means nothing here: AC does not read WBCAR_TOP or WBTYRE_TOP at all when
	--TYPE=STRUT. On a strut the arc the tie rod has to match is the LOWER ARM'S, and the way to
	--match it is the textbook one - run the rod parallel to that arm, the same length, a little
	--above it.
	--
	--That is what the stock cars do, unanimously. Across 38 strut front axles the two ends of
	--the tie rod differ in height by a median of exactly zero and never by more than 25 mm, and
	--each end sits about 30 mm above its own lower pivot. Interpolating towards the phantom
	--upper wishbone instead put our ends 218 mm apart in height, five times the worst car in
	--the fleet, and that is the linkage that folded at full lock.
	if isStrut then
		local above = wheelRadius * 0.10

		steerCarX = corner.lowerCarX
		steerCarY = corner.lowerCarY + above
		steerTyreX = corner.lowerTyreX
		steerTyreY = corner.lowerTyreY + above
	end

	--THE ARM'S REACH SCALES WITH THE CAR. 0.15 m was fixed: a fifth of a normal car's half
	--track, but nearly 40% of a pedal car's, which is a steering arm longer than the upright
	--it turns - and at full lock the linkage folds through itself and the suspension breaks.
	local steerReach = halfTrack * 0.20

	--The rack end is a chassis pivot and takes the whole delta. The REACH - the z both ends
	--share, which is what gives the steering its moment arm - is 0.20 of half track, so it
	--takes 0.20 of it. Both ends resolve the same token, so the tie rod cannot come out
	--skewed no matter what the delta turns out to be.
	local reach = SuspX(label, steerReach, 0.20)

	out[#out + 1] = string.format("WBCAR_STEER=%s, %.4f, %s",
		SuspX(label, steerCarX), steerCarY, reach)
	out[#out + 1] = string.format("WBTYRE_STEER=%.4f, %.4f, %s",
		steerTyreX, steerTyreY, reach)
	out[#out + 1] = ""
	out[#out + 1] = string.format("SPRING_RATE=%.0f", opts.springRate)
	out[#out + 1] = string.format("PROGRESSIVE_SPRING_RATE=%.0f",
		NumberOr(opts.progressiveRate, 0))
	--Scaled off the spring rather than fixed. The old flat 500000 was three to fifteen
	--times what stock cars use, so any car that touched its bump stops was catapulted.
	out[#out + 1] = string.format("BUMP_STOP_RATE=%.0f", opts.bumpStopRate)
	--AUTOMATION'S OWN TRAVEL, WITH NOTHING ADDED.
	--
	--Adding the static sag has been tried twice and taken out twice. The second time it was
	--prompted by a setup-screen test on the Beret 1400 B - softening the front wheel rate from
	--20 to 12 N/mm dropped the nose about 7 mm where free springs predict 79 - which read like
	--a car resting on its stop. Moving the stop 119 mm further out then changed NOTHING, and
	--the Height slider still lowered the car freely, so the car was never on it. The car was
	--on its PACKERS instead - see below.
	local travelUp = opts.travelUp

	out[#out + 1] = string.format("BUMPSTOP_UP=%.4f", travelUp)
	out[#out + 1] = string.format("BUMPSTOP_DN=%.4f", opts.travelDown)

	--THE PACKERS, WHICH WERE A FLAT 0.1 AND HELD THE SOFT CARS UP.
	--
	--PACKER_RANGE is SPRING DEFLECTION - how far the spring compresses from free before the
	--packers take over, at the bump stop's rate. 100 mm was harmless while every spring was
	--2.31x too stiff. With Automation's real rates a road car's front deflects 106-159 mm just
	--standing still, so it rested on its packers.
	--
	--MEASURED on both Berets, softening the front from 20 to 12 N/mm in the setup screen:
	--
	--    packers at 100 mm, 100000 N/m    predicts  8.1 mm   read  8.0 on both cars
	--    no packers                       predicts 87 mm
	--    old Beret, 46.2 -> 27 N/mm       predicts 40.4 mm   read 40.4 (88 mm, just under)
	--
	--and indifferent to BUMPSTOP_UP and to progressive springs, both of which were tried.
	--
	--SO THE PACKERS GO WHERE AUTOMATION SAYS THE TRAVEL RUNS OUT: the static deflection (the
	--rod IS that figure, see StaticSagMetres) plus the travel remaining from there. The
	--installed cars put theirs a median 43 mm above static deflection, p90 94 mm - Automation's
	--own remaining travel lands in that same band.
	out[#out + 1] = string.format("PACKER_RANGE=%.4f", (opts.rodLength or 0.05) + travelUp)
	--THE LEVEL, SET FROM THE PHYSICS. Automation's numbers give the shape; this scales all
	--four so the axle lands on a stock-typical damping ratio for its own spring and mass.
	--Without it a soft car floats: see the note on TARGET_DAMPING_RATIO.
	local dampScale = DamperScale(opts.springRate, opts.cornerWeightN,
		opts.bump, opts.rebound)

	--WHERE THE DAMPER HANDS OVER TO ITS FAST CURVE, in metres per second.
	--
	--Both of these were 0.2, which is off the end of what anyone else uses: across 209
	--axles in the installed fleet, bump runs p10 0.03 to p90 0.12 and rebound p10 0.07 to
	--p90 0.14. At 0.2 the fast valving essentially never engaged, so a kerb or a sharp
	--ridge - exactly the inputs the fast curve exists for - was damped by the slow one.
	--
	--AND THEY ARE NOT THE SAME NUMBER. Writing one value for both was the other half of the
	--mistake; the fleet separates them consistently:
	--
	--                 p25    median    p75      mode
	--    bump        0.050    0.070   0.100    0.10 (45 of 209)
	--    rebound     0.100    0.110   0.120    0.12 (49 of 209)
	--
	--Rebound sits higher than bump on essentially every car, which is what a damper does:
	--it takes a faster movement to get a wheel extending than compressing, because bump is
	--driven by the road and rebound only by the spring pushing back.
	--
	--The medians are taken rather than the modes. Bump is the awkward one - its mode is
	--0.10 at p75 while its median is 0.07 - and the lower figure is the safer error here,
	--since it brings the fast curve in sooner and that curve is what was missing entirely.
	local BUMP_THRESHOLD = 0.07
	local REBOUND_THRESHOLD = 0.11

	out[#out + 1] = string.format("DAMP_BUMP=%.0f", opts.bump * dampScale)
	out[#out + 1] = string.format("DAMP_FAST_BUMP=%.0f", opts.fastBump * dampScale)
	out[#out + 1] = string.format("DAMP_FAST_BUMPTHRESHOLD=%.2f", BUMP_THRESHOLD)
	out[#out + 1] = string.format("DAMP_REBOUND=%.0f", opts.rebound * dampScale)
	out[#out + 1] = string.format("DAMP_FAST_REBOUND=%.0f", opts.fastRebound * dampScale)
	out[#out + 1] = string.format("DAMP_FAST_REBOUNDTHRESHOLD=%.2f", REBOUND_THRESHOLD)
	out[#out + 1] = string.format("STATIC_CAMBER=%.2f", opts.camber)
	out[#out + 1] = string.format("TOE_OUT=%.5f", opts.toeOut)
end


--HOW FAR ADVANCED TRIM RAISES THE REAR ABOVE THE FRONT, in metres.
--
--FrontRideHeight and RearRideHeight are editor sliders - Camshaft's own dialog warns they can
--break the BeamNG exporter, and measuring bears that out: they reach neither the wheel matrices
--nor the body mesh, so this is the only record of the car's attitude that survives an export.
--
--The scale is CALIBRATED BY EYE ON ONE CAR. Automation's WHEELBASE slider measured exactly
--1 cm per unit, but the sliders do not share a scale - Rear_Wheel_Offset reads 384 in the same
--table - so that does not carry over. 1.4 cm per unit is what matched a truck reading front 8
--rear 16 against its own Automation showroom. Eight of the eleven cars tested have these equal
--and cannot check it.
--
--Lives here, and is handed to the DLL through the geometry channel, because the BODY MESH and
--suspensions.ini both have to use the same number or the showroom and the sim disagree.
local RAKE_CM_PER_UNIT = 1.4


--WHERE AUTOMATION SAYS A WHEEL SITS: half the body's base track, plus that axle's wheel
--offset. In metres, per side.
--
--The DLL measures the wheel plane off the tyre matrix and that stays the source; this is the
--WITNESS it checks that measurement against, and it is worth having because it touches no
--mesh at all. A bus was built 30 cm per side narrow at the rear because the only witness
--available was its brake hub, which on a bus sits nowhere near the wheel.
--
--THE OFFSET IS IN MILLIMETRES, which needed settling because the note above says plainly
--that these sliders do not share a scale. Regressed over 19 axles of the cars exported so
--far, one unit is 1.034 mm; the bus alone would nearly do it, carrying 49.5 at the front and
--235.5 at the rear and landing 7.2 and 6.1 cm outboard of this sum - a wrong scale could not
--put those two within a centimetre of each other.
--
--The base track is the BODY's, not the reported track: the reported one already carries
--something else (+3 cm on one car, nothing on four others), while the base plus the offset is
--exactly what the editor's slider moves.
function CACExporter.WheelPlaneExpected(CarCalculator, settings, side)
	local trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local body = Sub(trim, "Body")

	if type(body) ~= "table" then
		body = Sub(Sub(Sub(CarCalculator, "CarInfo"), "PlatformInfo"), "Body")
	end

	local base = Sub(body, "Base" .. side .. "TrackWidth")
	local offset = Sub(settings, side .. "_Wheel_Offset")

	--BOTH OR NEITHER. A missing field means the DLL gets 0 and falls back to the brake hub,
	--which is what every car exported before this did.
	if not IsNumber(base) or not IsNumber(offset) then
		return 0
	end

	return base * 0.005 + offset * 0.001
end

local function RakeSliderHeight(CarCalculator)
	local trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local settings = Sub(trim, "AestheticSettings")

	if type(settings) ~= "table" then
		settings = Sub(Sub(CarCalculator, "CarInfo"), "AestheticSettings")
	end

	if type(settings) ~= "table" then
		return 0
	end

	local front = NumberOr(Sub(settings, "FrontRideHeight"), 0)
	local rear = NumberOr(Sub(settings, "RearRideHeight"), 0)

	return (rear - front) * RAKE_CM_PER_UNIT * 0.01
end


--HOW FAR EACH END SETTLES once AC applies gravity, in metres.
--
--SPRING_RATE IN AC IS ALREADY A WHEEL RATE. Modders convert their own spring rate by the
--motion ratio squared BEFORE writing it, so AC applies no ratio of its own and there is
--nothing to correct for. Camshaft's BeamNG exporter computes its precompression the same
--way - wheel weight over spring stiffness, no factor anywhere.
--
--This used to divide by a fitted 2.31. That constant was compensating for the sag being
--applied to the WRONG PARAMETER, not for any property of the suspension - see the note where
--it is used.
--
--Lives at file scope because suspensions.ini writes the ROD_LENGTH and setup.ini writes the
--RANGE that has to contain it. Two copies of this would drift, and a range that does not
--bracket the value means AC clamps the car to the wrong height.


function CACExporter.BuildSuspensionsIni(CarCalculator)
	--WHAT KIND OF SUSPENSION EACH END ACTUALLY IS. Automation says so per axle; we used to
	--write DWB for both regardless. Same path Camshaft's own BeamNG exporter reads.
	local platform = Sub(Sub(CarCalculator, "CarInfo"), "PlatformInfo")

	local frontSuspName = Sub(Sub(platform, "FrontSuspension"), "Name")
	local rearSuspName = Sub(Sub(platform, "RearSuspension"), "Name")

	local frontSuspType = SuspensionType(frontSuspName)
	local rearSuspType = SuspensionType(rearSuspName)

	--AC HAS NO FRONT SOLID AXLE. Its AXLE type is rear-only (it cannot steer), and a [FRONT]
	--TYPE=AXLE stops the car loading at all: "Cannot create suspension type: AXLE for wheel:0",
	--reported by a player on a truck within a day of the 0.2.0 release - not one export here had
	--ever had a solid front axle. Written as DWB, the same independent approximation every
	--front axle got before AXLE existed here; the rear keeps its real axle.
	if frontSuspType == "AXLE" then
		frontSuspType = "DWB"
	end

	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local SuspensionDetails = Sub(TrimInfo, "SuspensionDetails")

	--The tuning values sit in Front and Rear sub-tables, the same shape as TyreDetails.
	--An earlier version read them as flat FrontCamber/FrontSpringStiffness names and got
	--nothing, which is invisible in the output because every one has a plausible default.
	local frontSetup = Sub(SuspensionDetails, "Front")
	local rearSetup = Sub(SuspensionDetails, "Rear")

	local caseA = Sub(Sub(TrimInfo, "CachedSuspension"), "CaseA")
	local vectors = Sub(Sub(TrimInfo, "CachedCG"), "AllVectors")

	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local dynamicCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)

	if type(carParameters) ~= "table" then
		return nil
	end

	local wheelbase = NumberOr(Sub(carParameters, "length"), 2.5)
	local frontTrack = NumberOr(Sub(carParameters, "FrontTrackWidth"), 1.4)
	local rearTrack = NumberOr(Sub(carParameters, "RearTrackWidth"), 1.4)
	local wheelRadius = NumberOr(Sub(carParameters, "DrivenTyreRadius"), 0.3)

	local hCG = CentreOfGravityHeight(CarCalculator)
	local lF = NumberOr(Sub(dynamicCG, "l_f"), wheelbase * 0.5)

	-- h_rf and h_rr are roll centre heights relative to the CG, so adding the CG height
	-- brings them back to ground level. Front is normally the lower of the two.
	local rollCentreFront = hCG + NumberOr(Sub(carParameters, "h_rf"), -0.25)
	local rollCentreRear = hCG + NumberOr(Sub(carParameters, "h_rr"), -0.20)

	local frontCorner = BuildWishboneCorner(frontTrack * 0.5, wheelRadius, rollCentreFront)
	local rearCorner = BuildWishboneCorner(rearTrack * 0.5, wheelRadius, rollCentreRear)

	--Rates and corner weights from the one place setup.ini reads them too - see DamperInputs
	local damping = DamperInputs(CarCalculator)

	local fBump, fRebound, fFastBump, fFastRebound = DamperSplit(damping.frontRate)
	local rBump, rRebound, rFastBump, rFastRebound = DamperSplit(damping.rearRate)

	-- Per-axle unsprung mass, halved to the corner. The FULL corner mass: tyres.ini gives
	-- AC only an angular inertia, never a mass, so the wheel and tyre have to be in here
	-- or the car has no unsprung weight at all. An earlier version kept 55 per cent and
	-- produced 22.8 kg against a stock range of 36 to 57.
	local frontHub = NumberOr(Sub(Sub(vectors, "FrontUnsprung"), "Mass"), 60) * 0.5
	local rearHub = NumberOr(Sub(Sub(vectors, "RearUnsprung"), "Mass"), 60) * 0.5

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = string.format("; Roll centres from Automation: front %.4f m, rear %.4f m above ground",
									rollCentreFront, rollCentreRear)
	out[#out + 1] = string.format("; Roll centres actually built:   front %.4f m, rear %.4f m (held to the stock fleet's wishbone angles)",
									frontCorner.rollCentreUsed, rearCorner.rollCentreUsed)
	--The delta itself, written out by asking the token for zero plus one times it. The
	--figures above were computed against Automation's reported track, so this is how far
	--the chassis-side points were moved to put them where the real wheel is.
	out[#out + 1] = "; Wheel-plane correction on the chassis-side points: front "
			.. "@@GEO:SUSPX_FRONT|0.0000|1.0000@@ m, rear @@GEO:SUSPX_REAR|0.0000|1.0000@@ m"
	out[#out + 1] = "; Wishbone pickup points are synthesised to produce those heights, because"
	out[#out + 1] = "; Automation has no suspension geometry to export."
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=4"
	out[#out + 1] = ""
	out[#out + 1] = "[BASIC]"
	--MEASURED IF THE EXPORTER COULD MEASURE IT, exactly as TRACK is. Automation's own
	--figure travels as the fallback inside the token. A lifted truck reported 3.2 while
	--its own tyre matrices sat at +1.61526 and -1.75572, a real 3.371 - so AC drew the
	--wheels 85 mm inboard at each end and the wheelbase looked short.
	out[#out + 1] = string.format("WHEELBASE=@@GEO:WHEELBASE|%.4f@@", wheelbase)
	-- CG_LOCATION is the front weight fraction. The CG sits l_f from the front axle, so
	-- the front carries l_r/wheelbase - using l_f here would put the balance backwards.
	out[#out + 1] = string.format("CG_LOCATION=%.4f", (wheelbase - lF) / wheelbase)
	out[#out + 1] = ""
	--Automation's bar, plus the roll coupling of a torsion beam where there is one. See AxleARB.
	--TOKENS, because the measured track decides both - see ArbToken.
	local frontARBTotal, frontBeam, frontTwist = CACExporter.AxleARB(CarCalculator, "Front")
	local rearARBTotal, rearBeam, rearTwist = CACExporter.AxleARB(CarCalculator, "Rear")

	out[#out + 1] = "[ARB]"

	if frontBeam > 0 or rearBeam > 0 then
		out[#out + 1] = string.format(
			"; a torsion beam's own roll coupling is in here: front %.0f, rear %.0f as sized at"
			.. " Automation's track", frontBeam, rearBeam)
	end

	out[#out + 1] = "FRONT=" .. ArbToken("FRONT", frontARBTotal, frontTwist, frontBeam, 1.0, 0)
	out[#out + 1] = "REAR=" .. ArbToken("REAR", rearARBTotal, rearTwist, rearBeam, 1.0, 0)

	--Travel is millimetres. Rebound travel is the remaining travel Automation reports;
	--it has no separate bump figure, so that side is a convention.
	--WHAT EACH WHEEL CARRIES, for the sag the bump stops have to leave room for. Same two
	--sources the rest of the file uses for mass, and the same front fraction that is written
	--out as CG_LOCATION a few lines above.
	local totalMassKg = NumberOr(Sub(Sub(TrimInfo, "CachedCG"), "TotalMass"),
		NumberOr(Sub(Sub(TrimInfo, "Results"), "Weight"), 1000))

	local frontFraction = (wheelbase - lF) / wheelbase

	--A car whose CG is reported outside its own wheelbase is misread, and half is the only
	--safe thing to assume about it
	if not (frontFraction > 0.1 and frontFraction < 0.9) then
		frontFraction = 0.5
	end

	--THE SPRUNG CORNER WEIGHT the dampers are sized against, from DamperInputs. Camshaft's
	--BeamNG exporter reads CaseA's WheelWeight for this too; that figure is sprung weight, as
	--measured beside DamperInputs.
	local frontCornerN = damping.frontN
	local rearCornerN = damping.rearN


	--THE SAG GOES ON ROD_LENGTH, NOT ON BASEY. THIS IS THE WHOLE POINT.
	--
	--BASEY is the CENTRE OF GRAVITY's height above the hub - it is where the car's mass sits,
	--not where its body sits. Adding a static sag to it was raising the CG by the sag: 94 mm
	--on a truck whose CG is 720 mm, a 13% error in the one number that decides how a car
	--rolls. Every car this exporter has produced carried it.
	--
	--ROD_LENGTH is the ride height. It is what AC's own setup screen adjusts, it is an offset
	--from the suspension's design point, and measured on an exported car it moves the body
	--about 1.15 mm per mm. Raising it by the sag makes the car settle back to the height
	--Automation drew it at, without touching the CG.
	--
	--That also retires the 2.31 factor. It was fitted by eye to make BASEY-as-ride-height
	--land somewhere plausible, and it was compensating for the wrong knob rather than for any
	--property of the suspension.

	--BOTH RODS DECIDED HERE, before either axle is written and before setup.ini reads them.
	--
	--FROM THE MASS AND THE DISTRIBUTION, not from `cornerWeightN`. That comes from
	--`CachedSuspension.CaseA.FrontWheelWeight`, which on the gauge car implies a 32% front axle
	--against the 40.9% Automation itself publishes as `CachedCG.WeightDistribution` - and the
	--vector sum reproduces that 40.9% to five decimals, so the published figure is the one to
	--trust. Using CaseA made the rod 14.7 mm where the mass says 20.6, and the car came out
	--about six millimetres low.
	--
	--`cornerWeightN` is left alone for the dampers and bump stops, which is what it was
	--gathered for; only the ride height is moved onto the figure that has been checked.
	ROD_LENGTH_METRES.FRONT = ROD_PER_SAG * StaticSagMetres(totalMassKg * frontFraction * 0.5 * 9.81,
		frontHub, WheelRate(Sub(frontSetup, "SpringStiffness")))
	ROD_LENGTH_METRES.REAR = ROD_PER_SAG * StaticSagMetres(totalMassKg * (1 - frontFraction) * 0.5 * 9.81,
		rearHub, WheelRate(Sub(rearSetup, "SpringStiffness")))

	SuspensionAxle(out, "FRONT", frontCorner, {
		--THE CG ABOVE THE WHEEL CENTRE, and nothing else. No sag is added: BASEY is itself an
		--at-rest figure, so AC's equilibrium already lands the body at hCG. See the note above
		--SuspensionAxle for the measurement that settled it.
		baseY = -(hCG - wheelRadius),
		wheelRadius = wheelRadius,
		trackMetres = frontTrack,
		suspensionType = frontSuspType,
		suspensionName = frontSuspName,
		trackText = string.format("@@GEO:TRACK_FRONT|%.4f@@", frontTrack),
		hubMass = frontHub,
		rimOffset = NumberOr(Sub(Sub(Sub(TrimInfo, "TyreDetails"), "Front"), "Offset"), 0) * 0.001,
		springRate = WheelRate(Sub(frontSetup, "SpringStiffness")),
		progressiveRate = SpringProgression(TrimInfo,
			WheelRate(Sub(frontSetup, "SpringStiffness"))),
		--Cancels against the car's own sag - see StaticSagMetres.
		rodLength = ROD_LENGTH_METRES.FRONT,
		bumpStopRate = BumpStopRate(NumberOr(Sub(frontSetup, "SpringStiffness"), 30000)),
		travelUp = NumberOr(Sub(caseA, "TravelRemainingFront"), 60) * 0.001,
		--What one front wheel actually carries, for the sag the bump stop has to allow
		cornerWeightN = frontCornerN,
		casterDegrees = FRONT_CASTER_DEGREES,
		travelDown = 0.070,
		bump = fBump,
		rebound = fRebound,
		fastBump = fFastBump,
		fastRebound = fFastRebound,
		camber = NumberOr(Sub(frontSetup, "Camber"), 0),
		toeOut = ToeOut(NumberOr(Sub(frontSetup, "Toe"), 0))
	})

	SuspensionAxle(out, "REAR", rearCorner, {
		--Its own sag, not the front's - the two ends settle by different amounts and using one
		--figure for both would flatten out the attitude Automation gave the car
		baseY = -(hCG - wheelRadius),
		wheelRadius = wheelRadius,
		trackMetres = rearTrack,
		suspensionType = rearSuspType,
		suspensionName = rearSuspName,
		trackText = string.format("@@GEO:TRACK_REAR|%.4f@@", rearTrack),
		hubMass = rearHub,
		rimOffset = NumberOr(Sub(Sub(Sub(TrimInfo, "TyreDetails"), "Rear"), "Offset"), 0) * 0.001,
		springRate = WheelRate(Sub(rearSetup, "SpringStiffness")),
		progressiveRate = SpringProgression(TrimInfo,
			WheelRate(Sub(rearSetup, "SpringStiffness"))),
		--Cancels against the car's own sag - see StaticSagMetres.
		rodLength = ROD_LENGTH_METRES.REAR,
		bumpStopRate = BumpStopRate(NumberOr(Sub(rearSetup, "SpringStiffness"), 30000)),
		cornerWeightN = rearCornerN,
		--No caster on the rear: it has no steering axis to lean
		casterDegrees = 0,
		travelUp = NumberOr(Sub(caseA, "TravelRemainingRear"), 60) * 0.001,
		travelDown = 0.070,
		bump = rBump,
		rebound = rRebound,
		fastBump = rFastBump,
		fastRebound = rFastRebound,
		camber = NumberOr(Sub(rearSetup, "Camber"), 0),
		toeOut = ToeOut(NumberOr(Sub(rearSetup, "Toe"), 0))
	})

	--A SOLID AXLE NEEDS ITS LINKS, or it is an unconstrained body and flies off the car. Only
	--emitted when an axle was actually written - a wishbone car must not carry this section.
	if rearSuspType == "AXLE" then
		WriteAxleLinks(out, "REAR", rearSuspName, rearTrack)
	end

	if frontSuspType == "AXLE" then
		WriteAxleLinks(out, "FRONT", frontSuspName, frontTrack)
	end

	--Purely graphical nudges for wheel and suspension placement. Every stock car carries
	--the section, and zeroes are correct until there is a model to line up against.
	out[#out + 1] = ""
	out[#out + 1] = "[GRAPHICS_OFFSETS]"
	out[#out + 1] = "WHEEL_LF=0.0"
	out[#out + 1] = "SUSP_LF=0.0"
	out[#out + 1] = "WHEEL_RF=0.0"
	out[#out + 1] = "SUSP_RF=0.0"
	out[#out + 1] = "WHEEL_LR=0.0"
	out[#out + 1] = "SUSP_LR=0.0"
	out[#out + 1] = "WHEEL_RR=0.0"
	out[#out + 1] = "SUSP_RR=0.0"
	out[#out + 1] = ""
	out[#out + 1] = "[DAMAGE]"
	out[#out + 1] = "MIN_VELOCITY=40"
	out[#out + 1] = "GAIN=0.0004"
	out[#out + 1] = "MAX_DAMAGE=0.14"
	out[#out + 1] = "DEBUG_LOG=0"

	return JoinLines(out)
end


------------------------------------------------------------------------------------
-- tyres.ini
------------------------------------------------------------------------------------
--
-- Written for tyres.ini VERSION=10, which is what 97 of the 101 unpacked cars in a
-- stock Assetto Corsa install use. Not one Kunos car uses VERSION=7.
--
-- The three base classes below are not invented. Each number is the median of that key
-- across the stock cars whose compound falls in that class - 27 street, 13 semi-slick
-- and 38 race tyres - so a car exported from Automation lands in the same parameter
-- space as Kunos content rather than in one of our own making. What Automation actually
-- measures is layered on top, and marked as such in the file.

local TYRE_BASE = {
	STREET = {
		xmu = 0.28, dcamber0 = 1.10, dcamber1 = -13.0, camberGain = 0.122,
		pressureStatic = 31, pressureIdealDelta = 8, pressureSpring = 8362, pressureFlex = 0.45,
		pressureRR = 0.55, pressureD = 0.0040,
		flex = 0.000683, relax = 0.07587, speedSensitivity = 0.003602,
		frictionLimitAngle = 8.66, lsExpX = 0.8892, lsExpY = 0.8227,
		falloffLevel = 0.87, falloffSpeed = 4, cxMult = 1.02,
		rr1 = 0.00102, rrSlip = 4668, damp = 500,
		flexGain = 0.0307, radiusAngularK = 0.010, brakeDxMod = 0.05,
		surfaceTransfer = 0.014, patchTransfer = 0.00027, coreTransfer = 0.00059,
		internalCoreTransfer = 0.0054, frictionK = 0.05452, rollingK = 0.19,
		surfaceRollingK = 1.10156, coolFactor = 2.60,
		grainGain = 0.4, blisterGain = 0.3,
		peakTemp = 85, coldGrip = 0.78, hotGrip = 0.91, wearAt15 = 97.0
	},
	SEMISLICK = {
		xmu = 0.24, dcamber0 = 1.37, dcamber1 = -13.0, camberGain = 0.129,
		pressureStatic = 27, pressureIdealDelta = 5, pressureSpring = 8100, pressureFlex = 0.40,
		pressureRR = 0.55, pressureD = 0.0045,
		flex = 0.000535, relax = 0.07471, speedSensitivity = 0.003382,
		frictionLimitAngle = 7.41, lsExpX = 0.8463, lsExpY = 0.8300,
		falloffLevel = 0.86, falloffSpeed = 2, cxMult = 1.05,
		rr1 = 0.000607, rrSlip = 5065, damp = 500,
		flexGain = 0.0288, radiusAngularK = 0.010, brakeDxMod = 0.06,
		surfaceTransfer = 0.015, patchTransfer = 0.00027, coreTransfer = 0.00028,
		internalCoreTransfer = 0.0029, frictionK = 0.06446, rollingK = 0.18,
		surfaceRollingK = 1.071, coolFactor = 1.95,
		grainGain = 0.4, blisterGain = 0.4,
		peakTemp = 90, coldGrip = 0.75, hotGrip = 0.89, wearAt15 = 92.0
	},
	RACE = {
		xmu = 0.20, dcamber0 = 1.364, dcamber1 = -12.883, camberGain = 0.133,
		pressureStatic = 20, pressureIdealDelta = 8, pressureSpring = 9128, pressureFlex = 0.365,
		pressureRR = 0.40, pressureD = 0.0046,
		flex = 0.000586, relax = 0.09524, speedSensitivity = 0.00283,
		frictionLimitAngle = 6.78, lsExpX = 0.7984, lsExpY = 0.7717,
		falloffLevel = 0.875, falloffSpeed = 3, cxMult = 1.10,
		rr1 = 0.000512, rrSlip = 5256, damp = 500,
		flexGain = 0.0195, radiusAngularK = 0.0198, brakeDxMod = 0.05,
		surfaceTransfer = 0.018, patchTransfer = 0.00027, coreTransfer = 0.00133,
		internalCoreTransfer = 0.00287, frictionK = 0.08016, rollingK = 0.181,
		surfaceRollingK = 0.6732, coolFactor = 1.955,
		grainGain = 0.5, blisterGain = 0.5,
		peakTemp = 95, coldGrip = 0.72, hotGrip = 0.88, wearAt15 = 89.0
	}
}

-- Automation's seventeen compounds against the three measured classes. Where a compound
-- has no AC equivalent at all - Automation's off-road and drag tyres - it takes the
-- nearest class and an explicit pressure or temperature offset, and those offsets are
-- the only part of this table that is ours rather than measured.
--
-- THE NAME IS AUTOMATION'S OWN. An earlier version translated these into AC's vocabulary -
-- Long Life and Medium Compound both became "Street", Medium Race became "Slick Medium" -
-- on the grounds that an AC setup screen speaks AC. It collapsed distinct compounds onto
-- one word: a car on Long Life and a car on Sport Compound read identically in game while
-- behaving differently, and the compound the player actually chose in Automation survived
-- only in a comment. The car's own name is the more useful label, so it is kept.
--
-- `crossPly` marks the two compounds that are vintage BY CONSTRUCTION. Anything else old is
-- old because of WHEN IT WAS FITTED, which is a property of the car and not of this table -
-- see VINTAGE_BEFORE_YEAR.
local TYRE_COMPOUNDS = {
	TyreType_Utility_Name      = { base = "STREET",    display = "Utility",         short = "ST" },
	TyreType_LongHardRoad_Name = { base = "STREET",    display = "Long Life",       short = "LL", pressureOffset = 2 },
	TyreType_Medium_Name       = { base = "RACE",      display = "Medium Race",     short = "M" },
	TyreType_Hard_Name         = { base = "RACE",      display = "Hard Race",       short = "H", tempOffset = 4 },
	TyreType_Soft_Name         = { base = "RACE",      display = "Soft Race",       short = "S", tempOffset = -5 },
	TyreType_MedComp_Name      = { base = "STREET",    display = "Medium Compound", short = "SP", pressureOffset = -2 },
	TyreType_SportComp_Name    = { base = "SEMISLICK", display = "Sport Compound",  short = "SP", pressureOffset = 2, tempOffset = -4 },
	TyreType_SemiSlick_Name    = { base = "SEMISLICK", display = "Semi-Slick",      short = "SM" },
	TyreType_Drag_Name         = { base = "RACE",      display = "Drag Radial",     short = "DR", pressureOffset = -8 },
	TyreType_Wet_Name          = { base = "STREET",    display = "Wet Race",        short = "W", tempOffset = -14 },
	TyreType_Intermediate_Name = { base = "SEMISLICK", display = "Intermediate",    short = "I", tempOffset = -10 },
	TyreType_Offroad_Name      = { base = "STREET",    display = "Mud Terrain",     short = "MT", pressureOffset = -7, tempOffset = -6 },
	TyreType_SemiOffRoad_Name  = { base = "STREET",    display = "Semi Off-Road",   short = "AT", pressureOffset = -4, tempOffset = -4 },
	TyreType_AllTerrain_Name   = { base = "STREET",    display = "All Terrain",     short = "AT", pressureOffset = -3, tempOffset = -3 },
	TyreType_Rally_Name        = { base = "SEMISLICK", display = "Rally",           short = "R", pressureOffset = -4 },
	TyreType_CrossPly_Name     = { base = "STREET",    display = "Cross-Ply",       short = "VN", pressureOffset = 2, tempOffset = -4, crossPly = true },
	TyreType_CrossPlyRace_Name = { base = "SEMISLICK", display = "Cross-Ply Race",  short = "VR", pressureOffset = 2, tempOffset = -2, crossPly = true }
}

-- A car built before this is on vintage rubber whatever its compound is called, so the name
-- says so. A cross-ply is already vintage in itself and is left alone: "Vintage Cross-Ply"
-- says the same thing twice, and its short name begins with a V either way.
local VINTAGE_BEFORE_YEAR = 2000

-- A SECOND COMPOUND THAT IS THE SAME ON EVERY CAR. Every other number this exporter writes
-- is the car's own, which is right for driving it and useless for comparing two of them: a
-- 1960 car and a 2020 car differ by 0.76 against 1.25 of grip before anything about the
-- chassis is considered. Fitting both with one known tyre takes the rubber out of the
-- comparison, so what is left is the car.
--
-- Measured, not chosen. Across 70 stock semi-slick entries DX_REF has a median of 1.300 with
-- a quartile range of 1.300-1.320, DY_REF a median of 1.280, and the rolling coefficient
-- (ROLLING_RESISTANCE_0 over FZ0) a median of 0.00400. Semi-slick because it is the middle
-- of AC's three classes - a street tyre flatters a soft car and a slick flatters a stiff one.
--
-- The SIZE is still the car's own. A benchmark tyre that is the same width on a pedal car and
-- a GT car would not fit either, so only the compound is standardised: width, radius, rim,
-- inertia and carcass rate all stay as exported.
local STANDARD_TYRE = {
	name = "Standard Semi Slick",
	shortName = "SSM",
	class = "SEMISLICK",
	gripLong = 1.300,
	gripLat = 1.280,
	rollingResistance = 0.00400
}

-- KEEPING THE AI OFF THE BENCHMARK TYRE. The AI does not read COMPOUND_DEFAULT; it picks from
-- ai_tyres.ini, where each compound is listed by its SHORT_NAME with the longest race it will
-- be considered for. Give the standard tyre a one-kilometre limit and no race reaches it, so
-- the field stays on whatever the car was built with - which is the whole point of the car
-- being exported. Without this the AI took the benchmark tyre on every car not already on
-- slicks, because at 1.300 it out-grips anything Automation calls a road tyre.
--
-- 25 stock cars ship this file and the clean ones key it by SHORT_NAME exactly (bmw_v12lmr,
-- ferrari_f40_comp_bpr94 and others: H, M, S). Both compounds are listed rather than only the
-- one being excluded, because whether an unlisted compound counts as unrestricted or as
-- ineligible is not established, and naming both is correct either way.
local AI_MAX_KM_CAR = 1000
local AI_MAX_KM_BENCHMARK = 1

-- Fallback order for the substring match below. Longest and most specific first, so
-- "Cross-Ply Race" cannot be swallowed by "crossply" and "Semi Off-Road" cannot be
-- swallowed by "offroad".
local COMPOUND_SEARCH_ORDER = {
	"crossplyrace", "crossply", "semislick", "semioffroad", "allterrain", "longhardroad",
	"sportcomp", "medcomp", "intermediate", "offroad", "utility", "rally", "drag",
	"wet", "soft", "medium", "hard"
}

local COMPOUND_ALIASES = {
	crossplyrace = "TyreType_CrossPlyRace_Name",
	crossply     = "TyreType_CrossPly_Name",
	semislick    = "TyreType_SemiSlick_Name",
	semioffroad  = "TyreType_SemiOffRoad_Name",
	allterrain   = "TyreType_AllTerrain_Name",
	longhardroad = "TyreType_LongHardRoad_Name",
	sportcomp    = "TyreType_SportComp_Name",
	medcomp      = "TyreType_MedComp_Name",
	intermediate = "TyreType_Intermediate_Name",
	offroad      = "TyreType_Offroad_Name",
	utility      = "TyreType_Utility_Name",
	rally        = "TyreType_Rally_Name",
	drag         = "TyreType_Drag_Name",
	wet          = "TyreType_Wet_Name",
	soft         = "TyreType_Soft_Name",
	medium       = "TyreType_Medium_Name",
	hard         = "TyreType_Hard_Name"
}


-- True when needle occurs anywhere in haystack. string.find is not proven to exist in
-- the sandbox, but gsub is, and its second return is the replacement count.
local function Contains(haystack, needle)
	local _, count = string.gsub(haystack, needle, "")

	return count > 0
end


-- Resolves whatever Tyres.Name gave us to one of the seventeen compounds. The exact
-- token is the normal path; the normalised substring match is insurance in case a
-- future build hands the exporter a localised label like "Semi-Slick" instead.
local function ResolveCompound(typeName)
	if type(typeName) ~= "string" then
		return TYRE_COMPOUNDS.TyreType_Medium_Name, "TyreType_Medium_Name"
	end

	local exact = TYRE_COMPOUNDS[typeName]

	if exact ~= nil then
		return exact, typeName
	end

	local normalised = string.gsub(string.lower(typeName), "[^abcdefghijklmnopqrstuvwxyz]", "")
	normalised = string.gsub(normalised, "^tyretype", "")
	normalised = string.gsub(normalised, "name$", "")

	for i = 1, #COMPOUND_SEARCH_ORDER do
		local candidate = COMPOUND_SEARCH_ORDER[i]

		if Contains(normalised, candidate) then
			local key = COMPOUND_ALIASES[candidate]

			return TYRE_COMPOUNDS[key], key
		end
	end

	return TYRE_COMPOUNDS.TyreType_Medium_Name, typeName
end


-- Rotational inertia of one wheel. Kunos document ANGULAR_INERTIA as "rim + tyre +
-- brake disc together", so all three go in. The rim sits between a solid disc (0.5) and
-- a ring (1.0) because its mass is biased towards the barrel, the tyre is nearly all
-- tread and bead so it is close to a ring, and the disc is a band around its own radius.
local function WheelInertia(rimMass, tyreMass, discMass, rimRadius, outerRadius, discRadius)
	local rim = 0.60 * NumberOr(rimMass, 10) * rimRadius * rimRadius
	local tyreK = 0.85 * NumberOr(tyreMass, 9)
	local disc = 0.60 * NumberOr(discMass, 4) * discRadius * discRadius

	local total = rim + tyreK * outerRadius * outerRadius + disc

	if total < 0.2 then
		total = 0.2
	end

	--AND AS A FORMULA IN THE TYRE RADIUS, for the DLL to finish with the MEASURED radius. The
	--tyre term is the only part that depends on it; see TYRE_FIT in ResolvePlainTokens.
	return total, rim + disc, tyreK
end


--The ANGULAR_INERTIA text: the figure at Automation's quoted radius, plus the formula that
--recomputes it at the drawn one.
local function InertiaToken(axle, total, fixed, tyreK)
	return string.format("@@GEO:TYRE_FIT_%s|%.4f|%.6f|0|%.6f|0.2@@", axle, total, fixed, tyreK)
end


-- Grip. Automation carries u_x and u_y in a plain, an "_Export" and an
-- "_ExportLoadScaled" flavour. Field names differ per axle: u_xf_* on the front, u_xr_*
-- on the rear.
--
-- The **plain** pair is what goes into AC, not "_Export". A first export showed the
-- "_Export" figures coming out identical on both axles - 1.3035 front and rear - while
-- the plain ones differ (1.3337 front, 1.3575 rear) and the two tables are otherwise
-- distinct, so "_Export" looks like a bare compound coefficient and the plain pair like
-- the grip at that axle's actual load and width. AC's DX_REF is defined as the grip at
-- FZ0, and FZ0 here is that axle's static load, so the load-aware pair is the one that
-- matches the definition - and it keeps the front/rear difference Automation modelled
-- instead of flattening it.
--
-- The longitudinal figure transfers straight across - Automation's 1.304 for the Bweb's
-- semi-slicks against 1.32 on the closest stock AC semi-slick. The lateral one does not:
-- Automation puts u_y at 0.82 of u_x, while every one of the 86 stock v10 cars sits
-- between 0.966 and 1.056, median exactly 1.000. The two are plainly normalised
-- differently.
--
-- **SO LATERAL GRIP IS SET EQUAL TO LONGITUDINAL, DY_REF = DX_REF.** The ratio used to be
-- carried across clamped to 0.97-1.03, on the idea that a relatively weak lateral tyre should
-- land at the bottom of AC's band. Measured over every exported car, 2026-09-12, the clamp
-- bound on ALL THIRTY AXLES: Automation's ratio is always well below 0.97, so it carried no
-- information at all, and the only thing the clamp did was take 3% of cornering grip off
-- every car - putting all of them at the second percentile of the installed fleet. The
-- fleet's median is exactly 1.000, and that is what is written now.
-- WHAT AUTOMATION ACTUALLY HANDED OVER FOR THE TYRES, written into the file as comments.
--
-- Reported 2026-09-23: testers say raising a tyre's QUALITY in Automation has strange effects on
-- grip. Nothing in the exporter reads quality - the grip it writes is Automation's own u_x, so
-- whatever quality does to that comes across by itself - and the question cannot be answered from
-- outside Automation, because these parameters exist only while the game is running. They are not
-- in the api dump, the game's own scripts are encrypted, and no two exported cars differ by
-- quality alone.
--
-- So the export writes them down. Two exports of one car at two quality settings, and a diff of
-- these lines, says exactly what quality moves and by how much. Every numeric field in the
-- parameter table is listed, not a chosen few, because the interesting one may well be a field
-- nothing here has ever read.
local function TyreParameterNotes(out, label, params, quality)
	out[#out + 1] = "; " .. label .. " tyre, as Automation handed it over"

	if type(params) ~= "table" then
		out[#out + 1] = ";   (no parameter table)"
		return
	end

	if IsNumber(quality) then
		out[#out + 1] = string.format(";   quality setting %d", quality)
	end

	--Sorted, so two exports diff cleanly. `pairs` is not guaranteed in this sandbox; without
	--it the fields this exporter knows about are still written.
	local names = {}

	if pairs ~= nil then
		SafeCall(function()
			for key, value in pairs(params) do
				if type(value) == "number" then
					names[#names + 1] = tostring(key)
				end
			end

			table.sort(names)

			return true
		end)
	end

	if #names == 0 then
		names = { "u_xf", "u_xf_Export", "u_xf_ExportLoadScaled", "u_xr", "u_xr_Export",
			"u_xr_ExportLoadScaled", "u_yf", "u_yf_Export", "u_yr", "u_yr_Export",
			"u_r", "r_f", "r_r", "OptimalWidth" }
	end

	local line = ";  "
	local onLine = 0

	for i = 1, #names do
		local value = Sub(params, names[i])

		if IsNumber(value) then
			line = line .. string.format(" %s=%.5g", names[i], value)
			onLine = onLine + 1

			--Four to a line keeps it readable and keeps a diff pointed at the field that moved
			if onLine == 4 then
				out[#out + 1] = line
				line = ";  "
				onLine = 0
			end
		end
	end

	if onLine > 0 then
		out[#out + 1] = line
	end
end


local function AxleGrip(params, isFront)
	local longPlain, longExport

	if isFront then
		longPlain, longExport = "u_xf", "u_xf_Export"
	else
		longPlain, longExport = "u_xr", "u_xr_Export"
	end

	local longitudinal = Sub(params, longPlain)

	if not IsNumber(longitudinal) then
		longitudinal = Sub(params, longExport)
	end

	longitudinal = NumberOr(longitudinal, 1.10)

	return longitudinal, longitudinal
end


-- Automation knows the width this tyre type wants to be for the load it is carrying.
-- Narrower than that means running higher pressure to keep the carcass in shape, wider
-- means lower. The class base is the cold pressure at exactly optimal.
--
-- The swing is deliberately gentler than the ratio alone suggests, and clamped to six
-- psi either way: the Bweb is a 723 kg car on 225/245 semi-slicks, a third wider than
-- optimal, and taking the ratio at face value put it eight psi under a stock AC
-- semi-slick. AC's pressure model only stays useful within a few psi of PRESSURE_IDEAL.
local function AxlePressure(params, fittedWidthMm, basePressure)
	local optimal = Sub(params, "OptimalWidth")

	if not IsNumber(optimal) or not (fittedWidthMm > 0) then
		return basePressure
	end

	local offset = (optimal / fittedWidthMm - 1) * 11

	if offset < -6 then
		offset = -6
	elseif offset > 6 then
		offset = 6
	end

	return basePressure + offset
end


-- Vertical rate. Scales with section width and falls with sidewall height, which is the
-- shape of every published tyre rate table - the constant in front of it is ours, set so
-- a 225/40 R17 lands near the 200-230 kN/m the stock cars of that size carry.
-- The tyre's VERTICAL spring rate - how far it squashes under the car's weight.
--
-- THE FLEET BARELY VARIES THIS, and the old formula varied it enormously. Fitting RATE
-- against width and sidewall across 209 stock axles gives exponents of 0.20 and 0.05 -
-- which is to say almost none at all, landing every stock tyre between 273k and 288k
-- whatever its size. The old shape was inverse-proportional to sidewall height, so it
-- swung from 150k on a tall 64-profile tyre to 390k on a low 25-profile one.
--
-- That was visible in game rather than merely wrong. A 1664 kg sedan on tall tyres came
-- out at 150877 against a fleet median of 277560, so it squashed 33.4 mm under its own
-- weight where stock cars squash a median of 9.7 - the tyres looked flat, driving in a
-- straight line, on a car with no downforce.
--
-- The exponents are kept rather than collapsing this to a constant, because they are what
-- the fleet supports and a constant would be one more per-car number that is not per-car.
-- They just happen to be small. `profilePercent` still decides the sidewall, so a car whose
-- tyres Automation describes differently still moves - just not by a factor of two and a
-- half.
--- HOW FAR THE STOCK FLEET LETS A TYRE SQUASH UNDER ITS OWN STATIC WEIGHT, in metres.
--- Measured over the 124 readable cars, corner load against their own RATE: the median
--- squashes 10.2 mm, p90 14.6, p95 18.4, and only two cars in the whole fleet pass 20 mm -
--- a 2.2 tonne mod on 70000 N/m, which is broken, and a 2.85 tonne delivery van at 23.3.
--- So 20 mm is the fleet's own ceiling rather than a number chosen here, and it is a
--- CEILING: nothing below it is touched.
local MAX_STATIC_SQUASH = 0.020


--- Vertical rate. Scales with section width and falls with sidewall height, which is the
--- shape of every published tyre rate table - the constant in front of it is ours, set so
--- a 225/40 R17 lands near the 200-230 kN/m the stock cars of that size carry.
--- The tyre's VERTICAL spring rate - how far it squashes under the car's weight.
---
--- THE FLEET BARELY VARIES THIS, and the old formula varied it enormously. Fitting RATE
--- against width and sidewall across 209 stock axles gives exponents of 0.20 and 0.05 -
--- which is to say almost none at all, landing every stock tyre between 273k and 288k
--- whatever its size. The old shape was inverse-proportional to sidewall height, so it
--- swung from 150k on a tall 64-profile tyre to 390k on a low 25-profile one.
---
--- That was visible in game rather than merely wrong. A 1664 kg sedan on tall tyres came
--- out at 150877 against a fleet median of 277560, so it squashed 33.4 mm under its own
--- weight where stock cars squash a median of 9.7 - the tyres looked flat, driving in a
--- straight line, on a car with no downforce.
---
--- The exponents are kept rather than collapsing this to a constant, because they are what
--- the fleet supports and a constant would be one more per-car number that is not per-car.
--- They just happen to be small. `profilePercent` still decides the sidewall, so a car whose
--- tyres Automation describes differently still moves - just not by a factor of two and a
--- half.
---
--- AND NONE OF THAT KNOWS WHAT THE TYRE IS CARRYING, which is fine until a bus. The fleet
--- this was fitted to is 215 to 2850 kg, three to five kN on a tyre, so size alone tracks
--- load well enough to disappear into the noise - the regression of RATE against corner
--- load over those 124 cars has a log-log slope of 0.11, which is why load never came into
--- it. An 8.8 tonne bus puts 22 kN on a rear tyre. At the 301 kN/m its size asks for, that
--- squashes 71 mm - 42% of the sidewall gone, reported as tyres that look flat and soft.
---
--- So the size formula stands and the fleet's ceiling is applied under it: whatever rate
--- keeps this corner's static squash inside MAX_STATIC_SQUASH, if that is the stiffer of
--- the two. On the bus's rear that is 1.14 MN/m, which is also, independently, about what a
--- real 22.5 inch truck tyre at 7 bar measures - the fleet rule and the physical tyre agree,
--- which is the reason to trust extrapolating this far past the fleet at all.
---
--- Returns the rate, and the size figure it came from, so the file can say which one it is.
function CACExporter.VerticalRate(widthMetres, profilePercent, cornerLoadN)
	local sidewall = widthMetres * NumberOr(profilePercent, 45) * 0.01

	if sidewall < 0.040 then
		sidewall = 0.040
	end

	local fromSize = 413549 * (widthMetres ^ 0.20) * (sidewall ^ 0.05)
	local load = NumberOr(cornerLoadN, 0)

	--A car with no load figure gets exactly what it always got.
	if load > 0 then
		local fromLoad = load / MAX_STATIC_SQUASH

		if fromLoad > fromSize then
			return fromLoad, fromSize
		end
	end

	return fromSize, fromSize
end


-- Grip against tread temperature. Shaped after the stock curves rather than a parabola:
-- they sit near 0.75 stone cold, hold a broad plateau of 1.0 from about 60 to 100, and
-- fall away gently to roughly 0.89 by 200 degrees. An earlier version dropped to 0.55 at
-- both ends and peaked sharply, which made tyres far more temperature-critical than
-- anything Kunos ships.
--MORE LENIENT AT THE COLD END, 2026-09-08, at the user's request and to stop the same fault
--turning up on every low-energy car.
--
--Reported as "slow race cars cannot heat their tyres". The thermal values are NOT wrong - they
--are class medians off the stock cars, and a race slick genuinely wants 95 C and makes little
--rolling heat. The car simply cannot feed it, so it sits at the cold end of its own curve
--permanently. See [[ac-slow-cars-cold-race-tyres]].
--
--Two changes, both toward what the fleet already does rather than toward "easier":
--
--  COLD GRIP FLOOR of 0.80. Measured over 338 performance curves in the installed fleet, grip
--  at 0 C runs p25 0.70, MEDIAN 0.80, p75 0.85. The race class was writing 0.72 - inside the
--  range but at the quarter mark - so a cold race tyre lost 28% of its grip where a typical AC
--  tyre loses 20%. The floor moves race 0.72, semis 0.75 and street 0.78 all to the median.
--  Nothing is raised ABOVE what the fleet does.
--
--  PLATEAU STARTS 35 BELOW PEAK instead of 25. On the race class that is full grip from 60 C
--  rather than 70. For comparison tcurve_semis, which 78 cars use, is already at 0.98 by 60 C
--  with a peak of 75 - so a wide approach is normal and ours was the narrow one.
--
--Deliberately NOT changed: the plateau top, the hot falloff, and the per-class peakTemp. An
--overheating tyre is a different complaint and nobody has made it.
function CACExporter.BuildTyreThermalLut(peakTemp, coldGrip, hotGrip)
	--The fleet median, as a floor rather than a replacement - a class that already sits above
	--it keeps its own measured value.
	if coldGrip < 0.80 then
		coldGrip = 0.80
	end

	local plateauLow = peakTemp - 35
	local plateauHigh = peakTemp + 15

	local points = {
		{ 0, coldGrip },
		{ plateauLow * 0.30, coldGrip + (1.0 - coldGrip) * 0.55 },
		{ plateauLow * 0.65, coldGrip + (1.0 - coldGrip) * 0.88 },
		{ plateauLow, 1.0 },
		{ plateauHigh, 1.0 },
		{ plateauHigh + 20, 1.0 - (1.0 - hotGrip) * 0.30 },
		{ plateauHigh + 55, 1.0 - (1.0 - hotGrip) * 0.62 },
		{ 200, hotGrip }
	}

	local out = {}

	for i = 1, #points do
		out[#out + 1] = string.format("%.0f|%.3f", points[i][1], points[i][2])
	end

	return JoinLines(out)
end


-- Grip against accumulated wear. Two things about AC's wear curve are easy to get wrong
-- and were both wrong here before the stock files were read: the x axis is virtual
-- kilometres and only runs to about 15, and the y axis is a PERCENTAGE, not a fraction.
-- A curve written on a 0-to-1 scale reads as one percent grip.
-- HOW FAST THE COMPOUND WEARS, as grip remaining after fifteen kilometres.
--
-- MEASURED AS GRIP REMAINING AT 15 km, which is what this parameter IS - so the stock fleet
-- is read the same way rather than through some derived statistic. Interpolating all 107
-- installed cars' wear curves at 15 km, by tyre class:
--
--     class            stock median      ours was      now
--     ST street            97.00            96         97.0
--     SM semi-slick        92.00            88         92.0
--     S  soft slick        91.08 (p25 88)   84         89.0
--
-- All three ran fast, the race compound below even the soft-slick lower quartile. The
-- semi-slick is the one that showed: it is what the standard SSM benchmark tyre uses, so it
-- is on every car exported.
--
-- A FIRST PASS USED THE WRONG YARDSTICK and is worth not repeating: it compared the kilometre
-- at which each curve crosses 96% grip. That reads sensibly for stock curves, which run out
-- to 19-50 km, but OURS STOPS AT 15 - so a slower compound simply never reaches 96% inside
-- its own curve and the metric returns nothing. Measure the quantity the parameter controls,
-- at the point it controls it.
--
-- Raising the figure flattens the whole curve rather than moving where it ends, so wear drops
-- at every point regardless of what AC does past the last sample. That truncation at 15 km is
-- pre-existing and deliberately not relied on here; stock curves run further, and it is worth
-- revisiting on its own rather than folded into a wear-rate change.
function CACExporter.BuildTyreWearLut(gripAt15)
	local points = {
		{ 0, 99.5 },
		{ 0.3, 100.0 },
		{ 0.5, 99.9 },
		{ 1.0, 99.6 },
		{ 2.0, 99.1 }
	}

	--Beyond scrub-in it is a straight run down to the compound's fifteen-kilometre figure
	for km = 5, 15, 5 do
		points[#points + 1] = { km, 99.1 - (99.1 - gripAt15) * (km - 2) / 13 }
	end

	local out = {}

	for i = 1, #points do
		out[#out + 1] = string.format("%.1f|%.2f", points[i][1], points[i][2])
	end

	return JoinLines(out)
end


local function TyreAxleBlock(out, label, base, opts)
	out[#out + 1] = ""
	out[#out + 1] = "[" .. label .. "]"
	--THE COMPOUND'S OWN NAME, already carrying any vintage mark. Both arrive resolved
	--rather than being assembled here, so the two axles cannot disagree about what the
	--car is wearing.
	out[#out + 1] = "NAME=" .. tostring(opts.name)
	out[#out + 1] = "SHORT_NAME=" .. tostring(opts.shortName)
	out[#out + 1] = ""
	--WHERE THIS BLOCK'S NUMBERS CAME FROM. The standard benchmark compound shares the
	--car's dimensions but not its grip, so it says so rather than inheriting a heading
	--that would be half true.
	out[#out + 1] = opts.sourceNote or "; Exported from Automation"
	out[#out + 1] = string.format("WIDTH=%.4f", opts.width)
	--THE RADIUS IS THE ONE MEASURED OFF THE TYRE MESH, not the one Automation reports.
	--Automation gives a single figure for the car; on a staggered one it matches neither
	--axle, and writing it to both flattens the car's rake. The C++ measures each tyre and
	--fills this token in; opts.radius stays as the fallback.
	--The token key is the AXLE, not the section: a second compound writes [FRONT_1] but
	--still wants TYRE_RADIUS_FRONT, because there is only one front tyre to measure.
	out[#out + 1] = string.format("RADIUS=@@GEO:TYRE_RADIUS_%s|%.4f@@",
			opts.radiusKey or label, opts.radius)
	--AUTOMATION'S STATED RIM SIZE, NOT THE MESH. Measuring it was tried and reverted.
	--
	--The mesh includes the flange and the bead lip, so it comes out bigger than the rim
	--actually is: a nominal 16 inch wheel measured 16.4. Wheels are made in whole inches, and
	--a car advertising 16.4 inch rims is plainly wrong even though the number is closer to the
	--geometry. Automation states the real size and that is the right source.
	--
	--The sidewall is therefore slightly generous - 40 mm against a measured 35 on a small car,
	--because the tyre radius IS measured. That is the lesser fault.
	--
	--WRITTEN AS NOMINAL PLUS ONE INCH, AC's own convention. Kunos' files say so beside the key
	--("use 1 inch more than nominal"; the SDK's example writes 13 inch rims as 14) and the
	--unpacked stock cars follow it - the M4's 19 inch wheels go in as 20. Whatever reads the size
	--back takes the inch off again, so a nominal 18 written as 18 was shown as a 17 inch wheel
	--(player report, 2026-12-04). opts.rimRadius stays nominal for the wheel's inertia.
	out[#out + 1] = string.format("RIM_RADIUS=%.4f", opts.rimRadius + 0.0254 * 0.5)
	out[#out + 1] = "ANGULAR_INERTIA=" .. opts.inertia
	out[#out + 1] = string.format("FZ0=%.0f", opts.fz0)
	out[#out + 1] = string.format("DX_REF=%.4f", opts.gripLong)
	out[#out + 1] = string.format("DY_REF=%.4f", opts.gripLat)
	out[#out + 1] = string.format("ROLLING_RESISTANCE_0=%.2f", opts.rollingResistance0)
	out[#out + 1] = string.format("PRESSURE_STATIC=%.1f", opts.pressureStatic)
	out[#out + 1] = string.format("PRESSURE_IDEAL=%.1f", opts.pressureIdeal)
	out[#out + 1] = ""
	--WHICH OF THE TWO THIS IS. A car whose tyres are held to the fleet's squash ceiling is
	--the interesting case, and the figure its size asked for is what a reader wants next.
	if opts.rateSize and opts.rate > opts.rateSize * 1.001 then
		out[#out + 1] = string.format(
			"; The fitted size asks for %.0f, which under this corner's %.0f N would squash",
			opts.rateSize, NumberOr(opts.cornerLoadN, 0))
		out[#out + 1] = string.format(
			"; the tyre %.0f mm. Held to the %.0f mm no stock car passes - see VerticalRate.",
			NumberOr(opts.cornerLoadN, 0) / opts.rateSize * 1000,
			NumberOr(opts.cornerLoadN, 0) / opts.rate * 1000)
	else
		out[#out + 1] = "; Derived from the fitted size, with our own constant of proportion"
	end

	out[#out + 1] = string.format("RATE=%.0f", opts.rate)
	out[#out + 1] = ""
	out[#out + 1] = "; The legacy load-sensitivity pair. VERSION=10 runs on FZ0 with the"
	out[#out + 1] = "; LS_EXP exponents below, but 87 of 97 stock cars still carry these."
	out[#out + 1] = string.format("DX0=%.4f", opts.gripLong)
	out[#out + 1] = string.format("DX1=%.4f", -0.047)
	out[#out + 1] = string.format("DY0=%.4f", opts.gripLat)
	out[#out + 1] = string.format("DY1=%.4f", -0.047)
	out[#out + 1] = ""
	out[#out + 1] = "; Median of the " .. opts.sampleCount .. " stock AC cars in the "
			.. opts.className .. " class - not exported data"
	out[#out + 1] = string.format("DAMP=%.0f", base.damp)
	out[#out + 1] = string.format("LS_EXPX=%.4f", base.lsExpX)
	out[#out + 1] = string.format("LS_EXPY=%.4f", base.lsExpY)
	out[#out + 1] = string.format("ROLLING_RESISTANCE_1=%.6f", base.rr1)
	out[#out + 1] = string.format("ROLLING_RESISTANCE_SLIP=%.0f", base.rrSlip)
	out[#out + 1] = string.format("PRESSURE_SPRING_GAIN=%.0f", base.pressureSpring)
	out[#out + 1] = string.format("PRESSURE_FLEX_GAIN=%.3f", base.pressureFlex)
	out[#out + 1] = string.format("PRESSURE_RR_GAIN=%.3f", base.pressureRR)
	out[#out + 1] = string.format("PRESSURE_D_GAIN=%.4f", base.pressureD)
	out[#out + 1] = string.format("FLEX=%.6f", base.flex)
	out[#out + 1] = string.format("FLEX_GAIN=%.4f", base.flexGain)
	out[#out + 1] = string.format("RELAXATION_LENGTH=%.5f", base.relax)
	out[#out + 1] = string.format("SPEED_SENSITIVITY=%.6f", base.speedSensitivity)
	out[#out + 1] = string.format("CAMBER_GAIN=%.3f", base.camberGain)
	out[#out + 1] = string.format("DCAMBER_0=%.3f", base.dcamber0)
	out[#out + 1] = string.format("DCAMBER_1=%.3f", base.dcamber1)
	out[#out + 1] = string.format("FRICTION_LIMIT_ANGLE=%.2f", base.frictionLimitAngle)
	out[#out + 1] = string.format("XMU=%.3f", base.xmu)
	out[#out + 1] = string.format("FALLOFF_LEVEL=%.3f", base.falloffLevel)
	out[#out + 1] = string.format("FALLOFF_SPEED=%.1f", base.falloffSpeed)
	out[#out + 1] = string.format("CX_MULT=%.3f", base.cxMult)
	out[#out + 1] = string.format("RADIUS_ANGULAR_K=%.4f", base.radiusAngularK)
	out[#out + 1] = string.format("BRAKE_DX_MOD=%.3f", base.brakeDxMod)
	out[#out + 1] = "WEAR_CURVE=" .. opts.wearLut
end


--HOW FAST THE TYRE SHEDS HEAT, WHICH DEPENDS ON THE CAR'S MASS AND NOT ON ITS COMPOUND.
--
--Reported as a car that will not take heat: burnouts barely move the temperature. The thermal
--values were not obviously wrong - every one sits inside the fleet's p10 to p90 - but they are
--medians taken PER COMPOUND CLASS, and cooling turns out not to be a property of the compound.
--
--Measured over 110 installed cars, `COOL_FACTOR` against mass:
--
--      0-700 kg   n=20   1.25          1100-1300   n=23   2.03
--    700-900      n=19   1.50          1300-1600   n=13   2.26
--    900-1100     n=18   1.91          1600+       n=18   2.75
--
--Monotonic across every band, r = +0.58, and the fleet more than doubles it from the lightest
--cars to the heaviest. A 639 kg car was being given 1.955 - the cooling of something near 1100 kg
--- so it shed heat about half as fast again as its own weight class does.
--
--WHY MASS AND NOT COMPOUND. Heat INPUT scales with load, so a light car puts far less energy into
--its tyres, while a cooling constant does not care what the car weighs. The per-class figures
--looked like compound behaviour but the street class is simply heavier on average - the same
--confounding that makes the street class read 2.60 and the race class 1.955 when a race slick has
--no business cooling faster than a road tyre.
--
--FRICTION_K is left alone: the same measurement puts every band under 1100 kg at 0.0829 and the
--race class already writes 0.08016. It only falls away on heavy cars, where nobody has complained.
--ON BY DEFAULT, and `!classcooling!` in the car's description turns it off.
--
--The marker restores the per-compound-class figure the exporter used before. It exists because
--the mass table is a fleet median and a particular car may want its own answer - not because
--there is any doubt about the measurement. Same `!` convention as `!ev!`, read the same way.
function CoolingFollowsMass(CarCalculator)
	local text = DescriptionOf(CarCalculator)

	if text == "" then
		return true
	end

	return string.find(string.lower(text), "!classcooling!", 1, true) == nil
end


local COOL_BY_MASS = {
	{ 600, 1.25 }, { 800, 1.50 }, { 1000, 1.91 },
	{ 1200, 2.03 }, { 1450, 2.26 }, { 1800, 2.75 }
}

local function CoolFactorForMass(massKg, fallback)
	if not (massKg and massKg > 100) then
		return fallback
	end

	--Below and above the measured range, the nearest band stands rather than extrapolating.
	if massKg <= COOL_BY_MASS[1][1] then
		return COOL_BY_MASS[1][2]
	end

	local last = #COOL_BY_MASS

	if massKg >= COOL_BY_MASS[last][1] then
		return COOL_BY_MASS[last][2]
	end

	for i = 1, last - 1 do
		local a, b = COOL_BY_MASS[i], COOL_BY_MASS[i + 1]

		if massKg <= b[1] then
			local t = (massKg - a[1]) / (b[1] - a[1])

			return a[2] + (b[2] - a[2]) * t
		end
	end

	return fallback
end


local function ThermalBlock(out, label, base, thermalLut, massKg, byMass)
	out[#out + 1] = ""
	out[#out + 1] = "[" .. label .. "]"
	out[#out + 1] = string.format("SURFACE_TRANSFER=%.5f", base.surfaceTransfer)
	out[#out + 1] = string.format("PATCH_TRANSFER=%.5f", base.patchTransfer)
	out[#out + 1] = string.format("CORE_TRANSFER=%.5f", base.coreTransfer)
	out[#out + 1] = string.format("INTERNAL_CORE_TRANSFER=%.5f", base.internalCoreTransfer)
	out[#out + 1] = string.format("FRICTION_K=%.5f", base.frictionK)
	out[#out + 1] = string.format("ROLLING_K=%.4f", base.rollingK)
	out[#out + 1] = string.format("SURFACE_ROLLING_K=%.5f", base.surfaceRollingK)
	out[#out + 1] = string.format("COOL_FACTOR=%.3f",
		byMass and CoolFactorForMass(massKg, base.coolFactor) or base.coolFactor)
	out[#out + 1] = "GRAIN_GAMMA=1"
	out[#out + 1] = string.format("GRAIN_GAIN=%.2f", base.grainGain)
	out[#out + 1] = "BLISTER_GAMMA=1"
	out[#out + 1] = string.format("BLISTER_GAIN=%.2f", base.blisterGain)
	out[#out + 1] = "PERFORMANCE_CURVE=" .. thermalLut
end


function CACExporter.BuildTyresIni(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local TyreDetails = Sub(TrimInfo, "TyreDetails")

	local frontDetails = Sub(TyreDetails, "Front")
	local rearDetails = Sub(TyreDetails, "Rear")

	local frontParams = SafeCall(CarCalculator.GetFrontTyreParameters, CarCalculator)
	local rearParams = SafeCall(CarCalculator.GetRearTyreParameters, CarCalculator)

	if type(frontParams) ~= "table" or type(rearParams) ~= "table" then
		return nil, nil, nil
	end

	local typeName = Sub(Sub(TrimInfo, "Tyres"), "Name")
	local compound, resolvedKey = ResolveCompound(typeName)
	local base = TYRE_BASE[compound.base]

	local SAMPLE_COUNTS = { STREET = "27", SEMISLICK = "13", RACE = "38" }

	-- Widths are millimetres and rim sizes inches. The radii are already metres, and the
	-- fallback from the overall diameter reproduces them exactly when they are missing.
	-- These radii are NOMINAL, as the wheel's inertia wants them; the RIM_RADIUS line adds
	-- AC's extra inch when it writes them (see TyreAxleBlock).
	local frontWidthMm = NumberOr(Sub(frontDetails, "Width"), 205)
	local rearWidthMm = NumberOr(Sub(rearDetails, "Width"), 205)

	local frontWidth = frontWidthMm * 0.001
	local rearWidth = rearWidthMm * 0.001

	local frontRimRadius = NumberOr(Sub(frontDetails, "Rim"), 16) * 0.0254 * 0.5
	local rearRimRadius = NumberOr(Sub(rearDetails, "Rim"), 16) * 0.0254 * 0.5

	local frontRadius = NumberOr(Sub(frontParams, "r_f"),
			NumberOr(Sub(frontDetails, "OverallDiameter"), 620) * 0.0005)
	local rearRadius = NumberOr(Sub(rearParams, "r_r"),
			NumberOr(Sub(rearDetails, "OverallDiameter"), 620) * 0.0005)

	-- Brake discs count towards the wheel's rotating inertia, and Automation gives both
	-- their mass and their diameter
	local Brakes = Sub(TrimInfo, "Brakes")
	local weights = Sub(TrimInfo, "CachedWeights")

	local frontDiscRadius = NumberOr(Sub(Sub(Brakes, "Front"), "Diameter"), 250) * 0.0005
	local rearDiscRadius = NumberOr(Sub(Sub(Brakes, "Rear"), "Diameter"), 250) * 0.0005

	local frontInertia = InertiaToken("FRONT", WheelInertia(Sub(weights, "frontRim"),
			Sub(weights, "frontTyre"), Sub(weights, "frontDisc"), frontRimRadius, frontRadius,
			frontDiscRadius))
	local rearInertia = InertiaToken("REAR", WheelInertia(Sub(weights, "rearRim"),
			Sub(weights, "rearTyre"), Sub(weights, "rearDisc"), rearRimRadius, rearRadius,
			rearDiscRadius))

	local frontLong, frontLat = AxleGrip(frontParams, true)
	local rearLong, rearLat = AxleGrip(rearParams, false)

	-- FZ0 is the load the reference grip is quoted at. Measured across 58 stock cars it
	-- is the static corner load, median ratio 1.05 - the cars well above that are all
	-- heavy-downforce, where the tyre lives far above its static load.
	local CachedCG = Sub(TrimInfo, "CachedCG")
	local dynamicCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)
	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

	local totalMass = NumberOr(Sub(CachedCG, "TotalMass"),
			NumberOr(Sub(Sub(TrimInfo, "Results"), "Weight"), 1000))

	local wheelbase = NumberOr(Sub(carParameters, "length"), 2.5)
	local lF = NumberOr(Sub(dynamicCG, "l_f"), wheelbase * 0.5)
	local frontFraction = (wheelbase - lF) / wheelbase

	local frontFz0 = totalMass * frontFraction * 0.5 * 9.80665
	local rearFz0 = totalMass * (1 - frontFraction) * 0.5 * 9.80665

	-- AC splits rolling resistance into a constant, a velocity-squared term and a slip
	-- term. Automation's u_r is a plain coefficient and lands on the constant one.
	--
	-- IT IS A COEFFICIENT THERE TOO, IN PER MILLE - not a force, which is what this used to
	-- write. Measured over the 124 readable cars in the library: ROLLING_RESISTANCE_0 is 10 at
	-- the median, 10 at the 25th percentile and 12 at the 75th, with a maximum of 19.5 - and it
	-- does not move with mass. A 700 kg car writes 10 and a 2850 kg van writes 10. A force would
	-- have to grow with the load it opposes, so the fleet's own figures say plainly that AC
	-- scales it by the load itself. Read as per mille, 10 is Crr 0.010, exactly the real range
	-- for a road tyre - and every coefficient Automation gives us lands in the fleet's band
	-- (u_r runs 0.0070 to 0.0110 across the cars exported so far, so 7 to 11).
	--
	-- WHAT IT COST. The old line multiplied the coefficient by the CORNER LOAD, so the figure
	-- grew with the car: unnoticed on a hatchback, where that product happens to land near the
	-- fleet's own number, and ruinous on anything heavy. An 8791 kg bus went out with 150.57,
	-- which reads as Crr 0.15 - fifteen times a tyre - for about 12 kN of drag. It was reported
	-- as a bus that would not pass 35 km/h at full throttle, in any gear, well below the limiter
	-- and with no wheelspin: a car stopped by its own tyres. CONFIRMED IN GAME 2026-09-19 by the
	-- one test that settles it - the tester set ROLLING_RESISTANCE_0=10 by hand and it drove
	-- normally. Every car we have exported was 3 to 6 times the fleet by this measure; only the
	-- bus was far enough out to be undrivable.
	local rollingCoefficient = NumberOr(Sub(frontParams, "u_r"), 0.0090)

	--Per mille, as the fleet writes it, and NOT multiplied by any load - see above.
	local rollingResistance = rollingCoefficient * 1000.0
	local standardRollingResistance = STANDARD_TYRE.rollingResistance * 1000.0

	local staticBase = base.pressureStatic + NumberOr(compound.pressureOffset, 0)

	local peakTemp = base.peakTemp + NumberOr(compound.tempOffset, 0)

	--THE YEAR THE CAR WAS BUILT, from the same place ui_car.json takes it. A 1975 car on
	--"Sport Compound" is not on 2025's sport compound. The GRIP already knows that, because
	--DX_REF is Automation's own u_x and it runs 0.76 on a 1960 car against 1.25 on a 2005
	--one - but nothing in the name said so. The V is a label on the car's era and nothing
	--more: what the compound DOES is still its class median, so a vintage tyre still warms
	--and wears like a modern one of its class.
	local modelYear = Sub(Sub(Sub(TrimInfo, "Time"), "Date"), "Year")

	local tyreName = compound.display
	local tyreShort = compound.short

	if IsNumber(modelYear) and modelYear < VINTAGE_BEFORE_YEAR and not compound.crossPly then
		tyreName = "Vintage " .. tyreName
		tyreShort = "V" .. tyreShort
	end

	local thermalLut = "tyres_thermal.lut"
	local wearLut = "tyres_wear.lut"

	local frontStatic = AxlePressure(frontParams, frontWidthMm, staticBase)
	local rearStatic = AxlePressure(rearParams, rearWidthMm, staticBase)

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Compound " .. tostring(resolvedKey) .. " -> " .. tyreName
			.. " (" .. compound.base .. " class)"
	out[#out + 1] = ";"
	out[#out + 1] = "; Only the block marked \"Exported from Automation\" is real car data."
	out[#out + 1] = "; The rest is the median of the stock AC cars in this class, so the car"
	out[#out + 1] = "; sits in the same parameter space as Kunos content."
	out[#out + 1] = ";"

	if CoolingFollowsMass(CarCalculator) ~= false then
		out[#out + 1] = string.format(
			"; COOL_FACTOR follows the car's MASS (%.0f kg), not its compound - measured over",
			NumberOr(Sub(Sub(TrimInfo, "CachedCG"), "TotalMass"), 0))
		out[#out + 1] = "; 110 stock cars, 1.25 under 700 kg rising to 2.75 over 1600 kg."
		out[#out + 1] = "; Put !classcooling! in the car's description to use the compound"
		out[#out + 1] = "; class figure instead."
	else
		out[#out + 1] = "; COOL_FACTOR is the compound class figure - !classcooling! is set in"
		out[#out + 1] = "; the car's description. Remove it to have cooling follow the mass."
	end
	--EVERY TYRE NUMBER AUTOMATION GAVE US - see TyreParameterNotes. This is what makes a
	--question like "what does quality do?" answerable from two exports and a diff.
	out[#out + 1] = ";"

	do
		local quality = Sub(Sub(TrimInfo, "QualitySettings"), "Tyres")

		TyreParameterNotes(out, "FRONT", frontParams, quality)
		TyreParameterNotes(out, "REAR", rearParams, quality)
	end

	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=10"
	out[#out + 1] = ""
	out[#out + 1] = "[VIRTUALKM]"
	out[#out + 1] = "USE_LOAD=1"
	out[#out + 1] = ""
	out[#out + 1] = "[EXPLOSION]"
	out[#out + 1] = "TEMPERATURE=350"
	out[#out + 1] = ""
	out[#out + 1] = "[COMPOUND_DEFAULT]"
	out[#out + 1] = "INDEX=0"

	--Both the rate and the size figure it came from, worked out once and used by the car's
	--own compound and by the benchmark alike - they are the same tyre, carrying the same car.
	local frontRate, frontRateSize = CACExporter.VerticalRate(frontWidth, Sub(frontDetails, "ProfileCalc"),
		frontFz0)
	local rearRate, rearRateSize = CACExporter.VerticalRate(rearWidth, Sub(rearDetails, "ProfileCalc"),
		rearFz0)

	TyreAxleBlock(out, "FRONT", base, {
		name = tyreName,
		shortName = tyreShort,
		className = compound.base,
		sampleCount = SAMPLE_COUNTS[compound.base],
		width = frontWidth,
		radius = frontRadius,
		rimRadius = frontRimRadius,
		inertia = frontInertia,
		fz0 = frontFz0,
		gripLong = frontLong,
		gripLat = frontLat,
		rollingResistance0 = rollingResistance,
		pressureStatic = frontStatic,
		pressureIdeal = frontStatic + base.pressureIdealDelta,
		rate = frontRate,
		rateSize = frontRateSize,
		cornerLoadN = frontFz0,
		wearLut = wearLut
	})

	TyreAxleBlock(out, "REAR", base, {
		name = tyreName,
		shortName = tyreShort,
		className = compound.base,
		sampleCount = SAMPLE_COUNTS[compound.base],
		width = rearWidth,
		radius = rearRadius,
		rimRadius = rearRimRadius,
		inertia = rearInertia,
		fz0 = rearFz0,
		gripLong = rearLong,
		gripLat = rearLat,
		rollingResistance0 = rollingResistance,
		pressureStatic = rearStatic,
		pressureIdeal = rearStatic + base.pressureIdealDelta,
		rate = rearRate,
		rateSize = rearRateSize,
		cornerLoadN = rearFz0,
		wearLut = wearLut
	})

	--Automation's own total, the same figure the ride height is built from.
	local massKg = NumberOr(Sub(Sub(TrimInfo, "CachedCG"), "TotalMass"), 0)
	local coolByMass = CoolingFollowsMass(CarCalculator) ~= false

	ThermalBlock(out, "THERMAL_FRONT", base, thermalLut, massKg, coolByMass)
	ThermalBlock(out, "THERMAL_REAR", base, thermalLut, massKg, coolByMass)

	--THE BENCHMARK COMPOUND, as index 1. COMPOUND_DEFAULT stays on 0, so nothing about the
	--car changes unless it is asked for in the setup screen. AC raises the compound selector
	--by itself once tyres.ini holds more than one - no setup.ini entry is needed, which is
	--what the 59 stock cars that ship several compounds do.
	--The C++ cuts the file here when the benchmark tyre is switched off, so this line is
	--a contract, not a comment. Everything the benchmark compound needs must follow it.
	out[#out + 1] = ""
	out[#out + 1] = "; ==== standard benchmark compound - removed unless the checkbox is ticked ===="

	local stdBase = TYRE_BASE[STANDARD_TYRE.class]
	local stdThermalLut = "tyres_thermal_std.lut"
	local stdWearLut = "tyres_wear_std.lut"

	--Its own class pressure, and no compound offset: the point of a standard tyre is that
	--it arrives in the same state on every car. The width and load correction still applies,
	--because that is about the wheel it is fitted to rather than about the compound.
	local stdFrontStatic = AxlePressure(frontParams, frontWidthMm, stdBase.pressureStatic)
	local stdRearStatic = AxlePressure(rearParams, rearWidthMm, stdBase.pressureStatic)

	TyreAxleBlock(out, "FRONT_1", stdBase, {
		name = STANDARD_TYRE.name,
		shortName = STANDARD_TYRE.shortName,
		radiusKey = "FRONT",
		sourceNote = "; Standard benchmark compound - the size is this car's, the rubber is not",
		className = STANDARD_TYRE.class,
		sampleCount = SAMPLE_COUNTS[STANDARD_TYRE.class],
		width = frontWidth,
		radius = frontRadius,
		rimRadius = frontRimRadius,
		inertia = frontInertia,
		fz0 = frontFz0,
		gripLong = STANDARD_TYRE.gripLong,
		gripLat = STANDARD_TYRE.gripLat,
		rollingResistance0 = standardRollingResistance,
		pressureStatic = stdFrontStatic,
		pressureIdeal = stdFrontStatic + stdBase.pressureIdealDelta,
		rate = frontRate,
		rateSize = frontRateSize,
		cornerLoadN = frontFz0,
		wearLut = stdWearLut
	})

	TyreAxleBlock(out, "REAR_1", stdBase, {
		name = STANDARD_TYRE.name,
		shortName = STANDARD_TYRE.shortName,
		radiusKey = "REAR",
		sourceNote = "; Standard benchmark compound - the size is this car's, the rubber is not",
		className = STANDARD_TYRE.class,
		sampleCount = SAMPLE_COUNTS[STANDARD_TYRE.class],
		width = rearWidth,
		radius = rearRadius,
		rimRadius = rearRimRadius,
		inertia = rearInertia,
		fz0 = rearFz0,
		gripLong = STANDARD_TYRE.gripLong,
		gripLat = STANDARD_TYRE.gripLat,
		rollingResistance0 = standardRollingResistance,
		pressureStatic = stdRearStatic,
		pressureIdeal = stdRearStatic + stdBase.pressureIdealDelta,
		rate = rearRate,
		rateSize = rearRateSize,
		cornerLoadN = rearFz0,
		wearLut = stdWearLut
	})

	ThermalBlock(out, "THERMAL_FRONT_1", stdBase, stdThermalLut, massKg, coolByMass)
	ThermalBlock(out, "THERMAL_REAR_1", stdBase, stdThermalLut, massKg, coolByMass)

	local ai = {}

	ai[#ai + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	ai[#ai + 1] = ";"
	ai[#ai + 1] = "; MAX_KM is the longest race the AI will consider a compound for, and the"
	ai[#ai + 1] = "; sections are keyed by SHORT_NAME. The benchmark tyre is here to compare"
	ai[#ai + 1] = "; cars, not to be raced on, so its limit puts it out of reach of any race"
	ai[#ai + 1] = "; and the AI drives the tyre this car was built with."
	ai[#ai + 1] = ""
	ai[#ai + 1] = "[" .. tyreShort .. "]"
	ai[#ai + 1] = string.format("MAX_KM=%d", AI_MAX_KM_CAR)
	ai[#ai + 1] = ""
	ai[#ai + 1] = "[" .. STANDARD_TYRE.shortName .. "]"
	ai[#ai + 1] = string.format("MAX_KM=%d", AI_MAX_KM_BENCHMARK)

	return JoinLines(out),
			CACExporter.BuildTyreThermalLut(peakTemp, base.coldGrip, base.hotGrip),
			CACExporter.BuildTyreWearLut(base.wearAt15),
			CACExporter.BuildTyreThermalLut(stdBase.peakTemp, stdBase.coldGrip, stdBase.hotGrip),
			CACExporter.BuildTyreWearLut(stdBase.wearAt15),
			JoinLines(ai)
end



------------------------------------------------------------------------------------
-- drs.ini - the rear wing opens
------------------------------------------------------------------------------------
--
--DRS IS ITS OWN FILE, not a key in aero.ini. That took finding: across 113 readable aero.ini
--there is not one DRS key, and the 43 [DYNAMIC_CONTROLLER] sections in them are all driven by
--SPEED_KMH, BRAKE, GAS, LONG or LATG - active aero that moves itself, never a driver-operated
--flap. Exactly one car in the library carries `data/drs.ini`, and it is the whole specification,
--Kunos' own comments included:
--
--    [HEADER]
--    VERSION=2
--
--    [WING_2]
--    MODE=ANGLE   ; ANGLE=uses the ANGLE value and not EFFECT, this angle will override any
--                 ; controller in the wing. EFFECT=Uses only the EFFECT value as a multiplier.
--    ANGLE=0      ; When in ANGLE mode, this value will be set in the wing when DRS is on
--
--    [DRS_ZONES]
--    IGNORE_ZONES=1
--
--WING_2 IS THE REAR WING in this exporter's own aero.ini - WING_0 carries the body's drag,
--WING_1 the front downforce, WING_2 the rear - so the section index is ours by construction and
--not a guess. The car it was read from uses WING_2 as well, which is a coincidence worth not
--relying on: if the wing layout in AeroIni ever changes, this has to change with it.
--
--ANGLE=0 flattens the wing while DRS is held, which is what the mechanism is for. MODE=ANGLE
--rather than EFFECT because it overrides any controller on that wing, and a car with active aero
--may well have one.
--
--IGNORE_ZONES=1 so it works anywhere rather than only inside a track's marked DRS zones. These
--are not Formula One cars and their wings are not regulated by a race director; a driver who has
--active aero should be able to use it on any track.
--NOT CALLED - see the note in DoExport where drs.ini used to be written. Kept because the
--format above is the only specification of it in the library, and a working DRS would need it:
--a rear wing whose lookup table actually varies with angle, which no exported car has today.
function DrsIni()
	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; This car has active aerodynamics, so its rear wing can be flattened."
	out[#out + 1] = "; WING_2 is the rear wing - see aero.ini, where WING_0 is the body's drag."
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=2"
	out[#out + 1] = ""
	out[#out + 1] = "[WING_2]"
	out[#out + 1] = "; ANGLE overrides any controller on the wing; 0 lays it flat."
	out[#out + 1] = "MODE=ANGLE"
	out[#out + 1] = "ANGLE=0"
	out[#out + 1] = ""
	out[#out + 1] = "; Usable anywhere. This is not a Formula One car and its wing is not"
	out[#out + 1] = "; regulated by a race director, so it is not confined to a track's zones."
	out[#out + 1] = "[DRS_ZONES]"
	out[#out + 1] = "IGNORE_ZONES=1"

	return JoinLines(out)
end


--DOES THIS CAR HAVE ACTIVE AERO? Automation says so in `TrimInfo.ActiveWing.Name`, which is a
--localisation key rather than a description: a car WITHOUT it reads exactly
--`ActiveAero_None_Name`.
--
--TESTED AGAINST "NONE" RATHER THAN FOR A KNOWN VALUE, deliberately. **Not one of the 46 cars
--exported here has active aero** - all 46 read ActiveAero_None_Name - so there is no positive
--example to match against, and a whitelist built from nothing would reject every real case. The
--absence is the only value that has been seen, so the absence is what is tested.
--
--`ActiveCooling.Name` is a DIFFERENT field that shares the ActiveAero_ prefix - one car in the
--library reads `ActiveAero_Cooling_Name` there - so this must read ActiveWing and nothing else.
--TAKES CarCalculator AS AN ARGUMENT, like every other reader in this file. There is no global
--path to the car: `CarCalculator` is a PARAMETER of the exporter entry point, and `CarInfo` and
--`TrimInfo` are locals rebuilt inside each function from it. The first version of this read a
--bare `TrimInfo`, which is nil here, so it returned false on every car including one with a
--wing - and the offline test missed it because the harness had defined TrimInfo as a global.
--Test the plumbing in the place the code actually runs, not in a harness that supplies what the
--real caller does not.
function CarHasActiveAero(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local ActiveWing = Sub(TrimInfo, "ActiveWing")

	local name = Sub(ActiveWing, "Name")

	if type(name) == "string" and name ~= "" then
		--`Value_NotAvailable` turns up in the Description of the same block on a car with none.
		return name ~= "ActiveAero_None_Name" and name ~= "Value_NotAvailable"
	end

	--FALLBACK ONLY. `ActiveWing.ActiveWing` is a boolean in the same block, and on the one car
	--with a wing that has been dumped it reads true. It is NOT the primary test and deliberately
	--sits below the name: the name has been read on 46 cars without active aero and on the one
	--with it, so it is known to separate the two, whereas this boolean has only ever been seen on
	--the positive side and nothing shows what a car without one puts here - or whether it is
	--present at all. An unproven field must not be allowed to overrule a proven one; it only gets
	--a say when the proven one is missing.
	local flag = Sub(ActiveWing, "ActiveWing")

	return flag == true
end

------------------------------------------------------------------------------------
-- aero.ini and ui/ui_car.json
------------------------------------------------------------------------------------

local AIR_DENSITY = 1.225
local GRAVITY = 9.80665
local RADIANS_PER_RPM = 0.10471975511965977
local WATTS_PER_BHP = 745.6999

-- Automation reports Front/RearDownForce as a mass at a fixed reference speed, not as a
-- coefficient. Two independent checks say that reference is 200 km/h in kilograms:
--
--   1. Reading the figures as newtons makes the Bweb's total front downforce (0.0029
--      Cl.A) SMALLER than BodyClFront alone (0.0165), which is impossible - wings only
--      ever add. In kilograms it comes out 0.0288, comfortably above the body.
--   2. The top-speed power balance leaves about 200 N unaccounted for beyond body drag.
--      In kilograms the downforce is ~790 N, so that residual is wing-induced drag at
--      L/D 6.3, which is an ordinary number. In newtons there is only 40 N of downforce
--      and the residual would have to be rolling resistance at three times the tyre's
--      own stated coefficient.
--
-- A fixed reference is also the only sensible design for a number shown in the game's
-- UI - referencing it to each car's own top speed would make the same wing read
-- differently on two cars. If this ever turns out to be wrong, it is one constant.
local DOWNFORCE_REFERENCE_SPEED = 200 / 3.6


-- Dynamic pressure at the downforce reference speed
local function ReferencePressure()
	return 0.5 * AIR_DENSITY * DOWNFORCE_REFERENCE_SPEED * DOWNFORCE_REFERENCE_SPEED
end


-- AC computes wing force as 0.5 * rho * v^2 * (CHORD * SPAN) * coefficient. Every wing
-- below is given CHORD = SPAN = 1, so the gain carries the full coefficient-times-area
-- product and the numbers in the file are directly comparable to a CdA or ClA.
local function CoefficientArea(downforceKg)
	return NumberOr(downforceKg, 0) * GRAVITY / ReferencePressure()
end


-- A flat curve at 1.0, shared by every wing. Automation gives one aero operating point
-- rather than a sweep, so angle of attack does nothing and the magnitude lives entirely
-- in CL_GAIN / CD_GAIN. Generating it keeps the mod self contained - a wing pointed at
-- a missing .lut stops the car loading.
function CACExporter.BuildAeroUnitLut()
	local out = {}

	for angle = -30, 30, 5 do
		out[#out + 1] = string.format("%d|1.0", angle)
	end

	return JoinLines(out)
end


local function WingBlock(out, index, opts)
	out[#out + 1] = ""
	out[#out + 1] = "[WING_" .. index .. "]"
	out[#out + 1] = "NAME=" .. opts.name
	out[#out + 1] = "CHORD=" .. (opts.chordKey and ("@@GEO:" .. opts.chordKey .. "|1.0@@") or "1.0")
	out[#out + 1] = "SPAN=" .. (opts.spanKey and ("@@GEO:" .. opts.spanKey .. "|1.0@@") or "1.0")
	--y may be a @@GEO:...@@ token rather than a number, so it is placed as text
	out[#out + 1] = string.format("POSITION=%.4f,%s,%.4f", opts.x, tostring(opts.y), opts.z)
	--An active wing replaces one of these with a real curve: the angle its controllers drive
	--indexes the lut, which is where the measured states live. Everything else keeps the flat
	--unit lut, which is Automation saying the device has one operating point.
	out[#out + 1] = "LUT_AOA_CL=" .. (opts.clLut or opts.lut)
	out[#out + 1] = "LUT_AOA_CD=" .. (opts.cdLut or opts.lut)
	--Flat as well: Automation models no ride-height sensitivity, so saying so explicitly
	--beats leaving AC to fall back on whatever was in memory
	out[#out + 1] = "LUT_GH_CL=" .. opts.lut
	out[#out + 1] = "LUT_GH_CD=" .. opts.lut
	--CL_GAIN is a coefficient times an AREA, and AC multiplies it by CHORD x SPAN. With both
	--at 1 the gain is the ClA outright; once they carry the device's real size the gain has
	--to lose that area again, which the @@GEODIV@@ form does on the DLL side.
	if opts.areaKey then
		out[#out + 1] = "CL_GAIN=@@GEODIV:" .. opts.areaKey
			.. "|" .. string.format("%.5f", opts.cl) .. "@@"
	else
		out[#out + 1] = string.format("CL_GAIN=%.5f", opts.cl)
	end
	out[#out + 1] = string.format("CD_GAIN=%.5f", opts.cd)
	out[#out + 1] = "ANGLE=0"
end


--ACTIVE AERO, AND WHY IT IS THREE STATES RATHER THAN FOUR.
--
--`GetTotalEffectiveArea(mode)` returns a DIFFERENT CdA per mode, and the mode argument is really
--read - a `NOT_A_MODE` control was tried and unknown strings fall back to ECONOMY, not to
--ACCELERATION. Measured on the GR3 GT3 Special (the one car here with an active wing):
--
--    ACCELERATION  0.7469     CORNERING  1.2704
--    ECONOMY       1.0371     BRAKING    2.7783
--
--ON A CAR WITHOUT AN ACTIVE WING ALL FOUR ARE THE SAME NUMBER. The Yugi returns 0.479776 for
--every mode and for nonsense, and its three `Wings*` tables are identical to the last digit. So
--the spread IS the wing, measured against a control rather than assumed - and a car with a fixed
--wing takes the old single-figure path below and is not touched by any of this.
--
--WHAT THE WINGS TABLES GIVE. `CarParameters.WingsAcceleration` / `WingsEconomy` / `WingsBraking`
--are arrays of `{ y, z, Area }` with y forward and z up in centimetres - the same numbers as
--fixture placement fields [3] and [4], so each entry can be matched to the `EFT_WING` fixture it
--belongs to. On the GR3 the six entries match the six wing fixtures in list order exactly. The
--areas:
--
--    acceleration   0.20588 front and rear      economy   0.43082 front / 0.47543 rear
--    braking        0.60500 front and rear
--
--THE AXLE SPLIT APPEARING ONLY IN ECONOMY IS THE TELL. At rest each axle sits at its own set
--inclination - 0.70 front, 0.78 rear on that car, and the bigger angle gives the bigger area. In
--acceleration and in braking every wing is driven to ONE common value: flat for the straight,
--full deflection as an air brake. That is an active wing doing its job, and it is why ECONOMY is
--taken as the resting state here rather than ACCELERATION.
--
--AND WHY CORNERING IS LEFT OUT. It has a total but NO wings table - only three exist - so its
--wing deployment is unknown and modelling it would mean inventing one. The two ends are the ones
--that matter anyway: braking is 2.7x the resting drag and acceleration 0.72x, while cornering is
--only 1.22x, so the car is near its resting state in a corner in any case. Three states, all
--measured, beats four with one guessed.
--**THE AXIS RUNS FROM ZERO UPWARDS, AND THAT IS NOT COSMETIC.**
--
--It used to be -10 (throttle) / 0 (rest) / +20 (braking), so the throttle controller had to output
--a NEGATIVE angle. That is unattested: across the library's 51 aero.ini dynamic controllers, **not
--one outputs a negative value**. Nine carry a negative DOWN_LIMIT, but every one of those is a
--floor under a positive lut, not a negative output. Seven cars stack more than one controller on a
--single wing and all of them keep every contribution non-negative.
--
--Stacked with `COMBINATOR=ADD`, one controller clamped to [-10, 0] and another to [0, +20] have
--to be reconciled by AC somehow, and whatever it does the observed result was that **braking moved
--the wing and throttle did not** - which is exactly what a floor of zero applied after the sum
--would produce. The car kept its resting drag on the straight and topped out unchanged.
--
--So the whole range is shifted to sit at or above zero: the throttle state IS zero, rest is a
--positive offset from it, and braking is further up still. Every controller contribution is then
--non-negative, which is the only arrangement the library actually demonstrates.
local ACTIVE_AERO_ACCEL_ANGLE = 0
local ACTIVE_AERO_REST_ANGLE = 10
local ACTIVE_AERO_BRAKE_ANGLE = 30

--The two pedal curves, as FILES because that is the only form aero.ini's controllers read.
local ACTIVE_AERO_GAS_LUT = "aero_ctrl_gas.lut"
local ACTIVE_AERO_BRAKE_LUT = "aero_ctrl_brake.lut"
local ACTIVE_AERO_LATG_LUT = "aero_ctrl_latg.lut"

--HOW MUCH OF THE CAR'S OWN CORNERING GRIP COUNTS AS "CORNERING". Below this fraction of the
--lateral g it can actually pull, the car is going straight enough to want the low-drag wing.
--Scaled by the car's own figure rather than a fixed g, because a road car and a GT3 disagree
--about what hard cornering is by a factor of two.
local ACTIVE_AERO_CORNER_FRACTION = 0.45


--A PEDAL CURVE: pedal travel in, wing angle out. Two points, because the pedal is linear and AC
--interpolates - the shape of the wing's response lives in FILTER and in the angle luts, not here.
--
--**AND A THIRD INPUT, BECAUSE THROTTLE ALONE IS DANGEROUS.** Reported from the car: with the wing
--worked by the pedals only, taking a fast corner flat - an Eau Rouge - flattens the wing at exactly
--the moment the car most needs the downforce, and it goes unstable. That is not a tuning
--complaint, it is the model being wrong: Automation has a separate CORNERING state precisely
--because a car at full throttle in a corner is not a car at full throttle on a straight, and with
--one angle axis the throttle cannot be the only thing that decides.
--
--So lateral g holds the wing up. It ADDS the resting offset back as cornering load builds, which
--means the straight-line case is untouched - no lateral g, no contribution, wing still flat, top
--speed unchanged - and the fast corner gets its downforce back.
--
--SIGNED INPUT, SYMMETRIC LUT, which is how the library does it: `formula_ds` runs `INPUT=LATG`
--against a V-shaped table with non-negative outputs and `DOWN_LIMIT=0`. A left-hander and a
--right-hander have to read the same, and a lut is the only place that can happen.
--
--THE THROTTLE ONE RUNS BACKWARDS, which is the trick that keeps everything positive. It does not
--pull the wing down as the throttle is applied; it HOLDS THE WING UP while the throttle is closed
--and lets go as it opens. Off the throttle it contributes the resting offset, at full throttle it
--contributes nothing and the wing falls to the zero that is the flat state.
function ActiveAeroPedalLut(atZero, atFull)
	return JoinLines({ string.format("0|%d", atZero), string.format("1|%d", atFull) })
end


--THE CORNERING CURVE: lateral g in, wing angle out, symmetric about zero.
--
--The wide guard points either side exist because a kerb or a spin can hand this far more g than
--the car can generate in a corner, and the table has to keep holding its top value there rather
--than run off the end of what was written.
function ActiveAeroLatgLut(cornerG, angle)
	return JoinLines({
		string.format("%.3f|%d", -10.0, angle),
		string.format("%.3f|%d", -cornerG, angle),
		"0.000|0",
		string.format("%.3f|%d", cornerG, angle),
		string.format("%.3f|%d", 10.0, angle),
	})
end


--THE ONE STATE AUTOMATION ACTUALLY SIMULATES A CURVE FOR, used here only to check the model.
--
--`AccelerationDetails.Acceleration.DownForce` is the car's TOTAL downforce in kilograms, step by
--step, against `Speed` in km/h. Downforce goes as the square of speed, so `F / v^2` is a constant
--for the whole run and one number describes the curve - on the GR3 it holds to +/-0.5% across all
--264 steps, which is what says this is a real channel and not a coincidence.
--
--Returned as a FRACTION OF THE RESTING DOWNFORCE so it can be compared with the area model
--directly. Nothing is driven by it - it is written into aero.ini as a cross-check, because a
--model that silently drifts away from the one measurement available is worse than no model.
--
--The low-speed end is skipped. The first steps sit near walking pace where the downforce is a
--fraction of a kilogram and the ratio is all rounding.
function MeasuredAccelerationDownforce(CarCalculator)
	local run = Sub(SafeCall(function() return CarCalculator.AccelerationDetails end),
		"Acceleration")
	local speed = Sub(run, "Speed")
	local force = Sub(run, "DownForce")

	if type(speed) ~= "table" or type(force) ~= "table" then
		return nil
	end

	local sum, count = 0, 0

	SafeCall(function()
		for step, v in pairs(speed) do
			local f = Sub(force, step)

			--Above 50 km/h, and a real number rather than the uninitialised denormal the
			--braking runs are full of.
			if IsNumber(v) and IsNumber(f) and v > 50 and f > 1 then
				sum = sum + f / (v * v)
				count = count + 1
			end
		end
		return true
	end)

	if count < 5 then
		return nil
	end

	local Results = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Results")
	local resting = NumberOr(Sub(Results, "FrontDownForce"), 0)
		+ NumberOr(Sub(Results, "RearDownForce"), 0)

	if resting <= 0 then
		return nil
	end

	local reference = DOWNFORCE_REFERENCE_SPEED * 3.6

	return (sum / count) * reference * reference / resting
end


--THE STATES, or nil for a car this does not apply to.
--
--Two things have to be true and BOTH are checked: Automation must say a wing is fitted, and the
--numbers must actually differ. The second is not redundant - it is what stops a car whose active
--wing does nothing measurable from being given three luts and a set of controllers that all
--describe the same aerodynamic state.
function ActiveAeroStates(CarCalculator)
	if SafeCall(CarHasActiveAero, CarCalculator) ~= true then
		return nil
	end

	local accel = SafeCall(CarCalculator.GetTotalEffectiveArea, CarCalculator, "ACCELERATION")
	local rest = SafeCall(CarCalculator.GetTotalEffectiveArea, CarCalculator, "ECONOMY")
	local brake = SafeCall(CarCalculator.GetTotalEffectiveArea, CarCalculator, "BRAKING")

	if not IsNumber(accel) or not IsNumber(rest) or not IsNumber(brake) or rest <= 0 then
		return nil
	end

	--One per cent either way. Below that there is nothing to model and the flat path is honest.
	if math.abs(accel - rest) / rest < 0.01 and math.abs(brake - rest) / rest < 0.01 then
		return nil
	end

	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

	--THE DEVICE AREAS, SUMMED PER AXLE. y is forward in centimetres, so y > 0 is a front device
	--and y < 0 is a rear one. SUMMED rather than averaged, because a fixed device and a moving one
	--now have to be added together and only a sum lets that happen.
	local function AxleAreas(name)
		local list = Sub(carParameters, name)

		--ZERO, NOT NIL. A car with no lips at all is the normal case and its fixed area really is
		--zero; handing back nil turns the perfectly ordinary "this car has no splitter" into an
		--arithmetic error one frame later. Caught by the harness, which has no Lips in its stub.
		if type(list) ~= "table" then
			return 0, 0
		end

		local frontSum, rearSum = 0, 0

		SafeCall(function()
			for _, device in pairs(list) do
				local y = Sub(device, "y")
				local area = Sub(device, "Area")

				if IsNumber(y) and IsNumber(area) then
					if y > 0 then
						frontSum = frontSum + area
					else
						rearSum = rearSum + area
					end
				end
			end
			return true
		end)

		return frontSum, rearSum
	end

	local accelFront, accelRear = AxleAreas("WingsAcceleration")
	local restFront, restRear = AxleAreas("WingsEconomy")
	local brakeFront, brakeRear = AxleAreas("WingsBraking")

	--**LIPS DO NOT MOVE, AND LEAVING THEM OUT WAS A 23 PER CENT ERROR.**
	--
	--`CarParameters.Lips` is a SINGLE table where `Wings` is three - one per state - and that
	--asymmetry is the whole point: a lip is a splitter, it is bolted on, and no amount of active
	--aero changes its angle. So an axle's downforce is a fixed part plus a moving part, and only
	--the moving part may be scaled.
	--
	--It matters most at the front. The GR3 carries five lips forward of the centre and two wings,
	--so nearly half its front downforce cannot move at all - scaling the whole axle by the wing
	--ratio said the front loses 52% of its downforce on the throttle when the truth is 28%.
	--
	--MEASURED, NOT ASSUMED. `AccelerationDetails.Acceleration` carries a real `DownForce` channel
	--against `Speed`, and it is a clean parabola - k = F/v^2 holds to +/-0.5% across 264 steps. It
	--says the acceleration state is **0.5843** of the resting state on this car. Wings alone
	--predict 0.4500; wings plus fixed lips predict 0.5672, which is within 3% and the rest is
	--body lift and the lips' own angle. The braking runs carry the same channel but it is never
	--filled - every value reads 3.58e-312, an uninitialised denormal - so braking cannot be
	--measured the same way and is left to the same area model that the throttle state validates.
	local lipFront, lipRear = AxleAreas("Lips")

	--HOW MUCH DOWNFORCE EACH AXLE HAS IN EACH STATE, as a multiple of its resting value.
	local function Ratio(moving, base, fixed)
		if not IsNumber(fixed) then
			fixed = 0
		end

		if IsNumber(moving) and IsNumber(base) and (base + fixed) > 0 then
			return (fixed + moving) / (fixed + base)
		end

		return 1.0
	end

	return {
		accel = accel,
		rest = rest,
		brake = brake,
		frontAccel = Ratio(accelFront, restFront, lipFront),
		frontBrake = Ratio(brakeFront, restFront, lipFront),
		rearAccel = Ratio(accelRear, restRear, lipRear),
		rearBrake = Ratio(brakeRear, restRear, lipRear),
		measuredAccel = MeasuredAccelerationDownforce(CarCalculator)
	}
end


--A THREE-POINT ANGLE LUT, WITH THE ENDS HELD.
--
--AC reads `LUT_AOA_CD` with the wing's angle and the controllers below move that angle, so the
--lut is where the measured states actually live. The guard points beyond each end exist because
--a controller can be asked for an angle outside the modelled range by a filter overshooting;
--repeating the end value there keeps the wing at its measured extreme instead of extrapolating
--into a number nothing measured.
function ActiveAeroLut(accelRatio, brakeRatio)
	local out = {}

	local span = ACTIVE_AERO_BRAKE_ANGLE - ACTIVE_AERO_ACCEL_ANGLE

	out[#out + 1] = string.format("%d|%.5f", ACTIVE_AERO_ACCEL_ANGLE - span, accelRatio)
	out[#out + 1] = string.format("%d|%.5f", ACTIVE_AERO_ACCEL_ANGLE, accelRatio)
	out[#out + 1] = string.format("%d|1.00000", ACTIVE_AERO_REST_ANGLE)
	out[#out + 1] = string.format("%d|%.5f", ACTIVE_AERO_BRAKE_ANGLE, brakeRatio)
	out[#out + 1] = string.format("%d|%.5f", ACTIVE_AERO_BRAKE_ANGLE + span, brakeRatio)

	return JoinLines(out)
end


--THE TWO PEDALS, ONE CONTROLLER EACH PER WING.
--
--`COMBINATOR=ADD` means several controllers stack on the same wing - checked against the cars
--that do it, the Koenigsegg Jesko runs two on its WING_2 - and each one's output is an angle
--added to the wing's own `ANGLE`. The pedals cannot both be down, so adding them is safe: full
--throttle gives the acceleration angle, full brake the braking angle, and lifting off returns to
--zero, which is the resting state.
--
--FILTER IS THE WING'S SPEED, and it is not a detail. Automation's three states are instantaneous
--snapshots; a real wing takes a moment to move, and without smoothing the car would gain and lose
--most of its drag on the same frame the driver touched a pedal.
--
--0.93 IS CHOSEN BY COMPANY, NOT BY ARITHMETIC. The library's 47 controller filters fall into two
--clusters - 21 at 0.80 and a tail at 0.90 / 0.99 / 0.995, against a handful near zero - which
--means the two ends of the range are BOTH in use and the units are not something to infer from
--the numbers alone. 0.93 sits inside the upper cluster, between the common 0.80 and the Jesko's
--0.99. **If the wing turns out to move too fast or too slowly, this is the value to change**, and
--the direction should be settled by driving rather than by working out a time constant.
function ActiveAeroControllers(out, wings)
	local index = 0

	for i = 1, #wings do
		--EVERY CONTRIBUTION IS NON-NEGATIVE. The throttle one holds the wing at the resting offset
		--while the pedal is closed, lateral g puts that offset back when the car is cornering
		--whatever the throttle is doing, and the brake one lifts it further from there.
		--
		--They can sum past the braking angle - braking into a corner gives rest + brake + corner -
		--and that is what the guard point beyond the top of each angle lut is for: the wing simply
		--stays at its fully deployed figure rather than reading off the end of the table.
		for _, drive in ipairs({
			{ input = "GAS", angle = ACTIVE_AERO_REST_ANGLE - ACTIVE_AERO_ACCEL_ANGLE,
				lut = ACTIVE_AERO_GAS_LUT },
			{ input = "LATG", angle = ACTIVE_AERO_REST_ANGLE - ACTIVE_AERO_ACCEL_ANGLE,
				lut = ACTIVE_AERO_LATG_LUT },
			{ input = "BRAKE", angle = ACTIVE_AERO_BRAKE_ANGLE - ACTIVE_AERO_REST_ANGLE,
				lut = ACTIVE_AERO_BRAKE_LUT }
		}) do
			out[#out + 1] = ""
			out[#out + 1] = "[DYNAMIC_CONTROLLER_" .. index .. "]"
			out[#out + 1] = string.format("WING=%d", wings[i])
			out[#out + 1] = "COMBINATOR=ADD"
			out[#out + 1] = "INPUT=" .. drive.input
			--**A FILE, NOT AN INLINE LUT, AND THAT DISTINCTION COST A ROUND.** The inline form
			--`LUT=(0=0|1=-10)` is real AC syntax and 289 files use it - but NONE of them are
			--aero.ini. Every one of the 51 `[DYNAMIC_CONTROLLER_*]` blocks in the library's
			--aero.ini files names a `.lut` FILE; the inline uses are all in electronics.ini and
			--the CSP `ctrl_*.ini` controllers. Written inline here the controller did not error,
			--it silently did nothing: the wing never moved on track and the car kept its resting
			--drag, which reads exactly like a feature that was never implemented.
			out[#out + 1] = "LUT=" .. drive.lut
			out[#out + 1] = "FILTER=0.93"

			--Its own contribution's range, and both now run from zero upwards - see the note
			--beside the angle constants for why nothing here is allowed to go negative.
			out[#out + 1] = string.format("UP_LIMIT=%d", drive.angle)
			out[#out + 1] = "DOWN_LIMIT=0"

			index = index + 1
		end
	end
end


--WHERE THE RESTING ANGLE FALLS ALONG THE ANIMATION, 0..1.
--
--The wing rests at angle 0, and the animation spans ACCEL..BRAKE - which is -10 to +20, so rest
--is a third of the way in rather than at the start. Both the .ksanim and wing_animations.ini are
--built from this one number so neither can drift from the other.
function ActiveAeroRestFraction()
	local span = ACTIVE_AERO_BRAKE_ANGLE - ACTIVE_AERO_ACCEL_ANGLE

	if span == 0 then
		return 0
	end

	return (ACTIVE_AERO_REST_ANGLE - ACTIVE_AERO_ACCEL_ANGLE) / span
end


--**IT LIVES HERE, BELOW THE ANGLE CONSTANTS, AND THAT IS NOT A TIDINESS CHOICE.**
--
--It reads ACTIVE_AERO_ACCEL_ANGLE and ACTIVE_AERO_BRAKE_ANGLE, which are file-scope LOCALS. A
--function written above them does not see them - it silently picks up a global of the same name,
--which is nil, and `string.format("%d", nil)` throws. The first version of this sat 4000 lines
--too high for exactly that reason. There is no pcall in Automation's sandbox, so that throw would
--not have produced a car without a wing animation; it would have produced no export at all.
--wing_animations.ini - the moving aerodynamic surface.
--
--AC drives this from the WING'S OWN ANGLE, which is the one the dynamic controllers in aero.ini
--are already moving: `MIN` and `MAX` are angles in degrees and the animation runs 0 to 1 across
--them. So the two files have to agree about the range, and they do it by both reading the same
--pair of constants rather than by each stating a number.
--
--WING=2 IS THE REAR. aero.ini writes three - 0 the body's drag, 1 the front axle, 2 the rear -
--and an active wing on the back of the car moves with the rear one. A car whose marked wing sits
--forward of the centre would want WING=1, which is why the axle is decided from the pivot rather
--than assumed.
--
--WRITTEN ONLY WHEN THE DLL HAS A MESH TO ANIMATE. The .ksanim is produced by the writer, from
--the node's own basis and pivot, and **a car naming a .ksanim that does not exist will not
--load** - so this returns nil unless the marker resolved to a real mesh.
function WingAnimationsIni(markers)
	local out = {}
	local wrote = 0

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; The moving aerodynamic surface named by a `~prop:` WING marker."
	out[#out + 1] = "; MIN and MAX are the wing's own angle in degrees, and they are the same"
	out[#out + 1] = "; range the [DYNAMIC_CONTROLLER] sections in aero.ini drive it over:"
	out[#out + 1] = string.format("; %d on the throttle, %d at rest, %d braking.",
		ACTIVE_AERO_ACCEL_ANGLE, ACTIVE_AERO_REST_ANGLE, ACTIVE_AERO_BRAKE_ANGLE)
	out[#out + 1] = ""

	for i = 1, #markers do
		local marker = markers[i]

		if marker.name == "wing" and marker.object ~= nil and marker.mesh ~= nil then
			--WHICH OF THE THREE WINGS MOVES IT. The pivot's forward coordinate is the same
			--number the aero model splits its axles on, so front and rear agree by construction.
			local wing = 2

			if marker.pivot ~= nil and NumberOr(marker.pivot.y, -1) > 0 then
				wing = 1
			end

			out[#out + 1] = string.format("[ANIMATION_%d]", wrote)
			out[#out + 1] = string.format("WING=%d", wing)
			out[#out + 1] = "FILE=" .. marker.object .. ".ksanim"
			out[#out + 1] = string.format("MIN=%d", ACTIVE_AERO_ACCEL_ANGLE)
			out[#out + 1] = string.format("MAX=%d", ACTIVE_AERO_BRAKE_ANGLE)
			out[#out + 1] = ""

			wrote = wrote + 1
		end
	end

	if wrote == 0 then
		return nil
	end

	return JoinLines(out)
end

function CACExporter.BuildAeroIni(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local Results = Sub(TrimInfo, "Results")

	-- GetTotalEffectiveArea returns CdA for a given aero mode. It is the total for the
	-- car, wings included - the same body with more wing angle returns a larger number -
	-- so all of the drag belongs on one body wing and none on the two lift wings, or it
	-- would be counted twice.
	--WHICH STATE THE CAR IS WRITTEN IN. With a fixed wing there is only one and the mode name
	--makes no difference - every mode returns the same number, verified on a control car. With an
	--active wing there are three, and the one written here is the RESTING state; the controllers
	--added at the bottom move the car to the other two.
	local active = ActiveAeroStates(CarCalculator)
	local dragArea

	if active ~= nil then
		dragArea = active.rest
	else
		dragArea = SafeCall(CarCalculator.GetTotalEffectiveArea, CarCalculator, "ACCELERATION")
	end

	if not IsNumber(dragArea) then
		local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
		local frontalArea = Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "PlatformInfo"), "Body"), "FrontalArea")

		dragArea = NumberOr(Sub(carParameters, "BodyCd"), 0.32) * NumberOr(frontalArea, 2.0)
	end

	local frontCl = CoefficientArea(Sub(Results, "FrontDownForce"))
	local rearCl = CoefficientArea(Sub(Results, "RearDownForce"))

	-- Where each force acts. AC measures a wing's POSITION from the centre of gravity,
	-- so the two axles fall at +l_f and -l_r and the body sits at the origin.
	local dynamicCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)
	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

	local wheelbase = NumberOr(Sub(carParameters, "length"), 2.5)
	local hCG = CentreOfGravityHeight(CarCalculator)
	local lF = NumberOr(Sub(dynamicCG, "l_f"), wheelbase * 0.5)
	local lR = NumberOr(Sub(dynamicCG, "l_r"), wheelbase - lF)

	-- Heights come from the car's own aero fixtures, filled in by the DLL once the meshes
	-- have arrived - the Lua cannot see the model. The defaults after the pipe are what this
	-- used to hardcode, and are what a car with no wing and no splitter still gets.
	--
	-- Height matters because downforce acting high makes a pitching moment about the CG that
	-- the same force acting low does not. A rear wing on a stalk is the case where guessing
	-- it costs the most.
	local frontHeight = "@@GEO:FRONT_AERO_Y|" .. string.format("%.4f", 0.10 - hCG) .. "@@"
	local rearHeight = "@@GEO:REAR_AERO_Y|" .. string.format("%.4f", 0.95 - hCG) .. "@@"

	local lut = "aero_unit.lut"

	--One lut per moving surface, named for what it drives. The body's carries drag and the two
	--axle wings carry downforce, so a car whose splitter is fixed and whose rear wing moves ends
	--up with a flat front curve and a real rear one without needing a special case.
	local bodyLut, frontLut, rearLut = nil, nil, nil
	local extraLuts = nil

	--THE CAR'S OWN CORNERING GRIP, which is what "hard cornering" is measured against. Automation
	--reports the lateral g it can actually pull; a fraction of that is the point beyond which the
	--wing is fully back up. A car with no figure falls back to something a road car could reach,
	--which errs towards keeping the downforce rather than towards losing it.
	local cornerG = NumberOr(Sub(Results, "Cornering"), 1.0) * ACTIVE_AERO_CORNER_FRACTION

	if cornerG < 0.15 then
		cornerG = 0.15
	end

	if active ~= nil then
		bodyLut = "aero_active_body.lut"
		frontLut = "aero_active_front.lut"
		rearLut = "aero_active_rear.lut"

		extraLuts = {
			[bodyLut] = ActiveAeroLut(active.accel / active.rest, active.brake / active.rest),
			[frontLut] = ActiveAeroLut(active.frontAccel, active.frontBrake),
			[rearLut] = ActiveAeroLut(active.rearAccel, active.rearBrake),

			--The pedal curves the controllers name. Written from the same constants the
			--controllers state, and written HERE so a controller can never name a file that
			--was not produced - a car pointing at a missing lut does not load.
			--Throttle closed holds the resting offset and full throttle lets it go; brake adds
			--on top of that. Both read zero to positive.
			[ACTIVE_AERO_GAS_LUT] = ActiveAeroPedalLut(
				ACTIVE_AERO_REST_ANGLE - ACTIVE_AERO_ACCEL_ANGLE, 0),
			[ACTIVE_AERO_BRAKE_LUT] = ActiveAeroPedalLut(
				0, ACTIVE_AERO_BRAKE_ANGLE - ACTIVE_AERO_REST_ANGLE),
			[ACTIVE_AERO_LATG_LUT] = ActiveAeroLatgLut(cornerG,
				ACTIVE_AERO_REST_ANGLE - ACTIVE_AERO_ACCEL_ANGLE)
		}
	end

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Drag is Automation's own effective frontal area, which already includes the"
	out[#out + 1] = "; wings, so it sits on WING_0 alone. WING_1 and WING_2 carry only the front and"
	out[#out + 1] = "; rear downforce, placed at their axles so the aero balance is a moment rather"
	out[#out + 1] = "; than a number."
	out[#out + 1] = string.format("; Downforce read as kilograms at %.0f km/h - see the exporter's Lua for why.",
			DOWNFORCE_REFERENCE_SPEED * 3.6)
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=2"

	--Drag acts at the centre of the frontal area, which is near enough the CG's own height
	WingBlock(out, 0, {
		name = "BODY", lut = lut, cdLut = bodyLut,
		x = 0.0, y = "0.0000", z = 0.0,
		cl = 0.0, cd = dragArea
	})

	WingBlock(out, 1, {
		name = "FRONT", lut = lut, clLut = frontLut,
		x = 0.0, y = frontHeight, z = lF,
		chordKey = "FRONT_AERO_CHORD", spanKey = "FRONT_AERO_SPAN",
		areaKey = "FRONT_AERO_AREA",
		cl = frontCl, cd = 0.0
	})

	WingBlock(out, 2, {
		name = "REAR", lut = lut, clLut = rearLut,
		x = 0.0, y = rearHeight, z = -lR,
		chordKey = "REAR_AERO_CHORD", spanKey = "REAR_AERO_SPAN",
		areaKey = "REAR_AERO_AREA",
		cl = rearCl, cd = 0.0
	})

	--THE CONTROLLERS GO LAST, because they name wings by index and every wing has to exist first.
	if active ~= nil then
		out[#out + 1] = ""
		out[#out + 1] = "; ACTIVE AERO. Automation gives this car three aerodynamic states and a"
		out[#out + 1] = "; different effective area in each. The figures above are the RESTING"
		out[#out + 1] = "; state; the controllers below move each wing's angle with the pedals and"
		out[#out + 1] = "; the luts turn that angle back into the other two measured states."
		out[#out + 1] = string.format(
			"; CdA: %.4f flat on the throttle, %.4f at rest, %.4f braking (%.2fx).",
			active.accel, active.rest, active.brake, active.brake / active.rest)
		out[#out + 1] = string.format(
			"; Downforce against rest - front %.2fx / %.2fx, rear %.2fx / %.2fx (throttle/brake).",
			active.frontAccel, active.frontBrake, active.rearAccel, active.rearBrake)
		out[#out + 1] = "; Lips are counted as FIXED area - Automation gives one Lips table and"
		out[#out + 1] = "; three Wings tables, so only wings move."
		out[#out + 1] = string.format(
			"; Lateral g puts the wing back up: fully restored by %.2f g, which is %.0f%% of the",
			cornerG, 100 * ACTIVE_AERO_CORNER_FRACTION)
		out[#out + 1] = string.format(
			"; %.2f g this car can pull. Without it a fast corner taken flat loses its downforce.",
			cornerG / ACTIVE_AERO_CORNER_FRACTION)

		if IsNumber(active.measuredAccel) then
			local predicted = (frontCl * active.frontAccel + rearCl * active.rearAccel)
				/ (frontCl + rearCl)

			out[#out + 1] = string.format(
				"; Cross-check: Automation's own simulated run makes the throttle state %.4f of",
				active.measuredAccel)
			out[#out + 1] = string.format(
				"; resting downforce. This model predicts %.4f, a %.1f%% difference.",
				predicted, 100 * (predicted - active.measuredAccel) / active.measuredAccel)
		end

		out[#out + 1] = "; Automation's CORNERING state is deliberately not modelled: it has a"
		out[#out + 1] = "; total but no per-wing table, so its wing angles are unknown."

		ActiveAeroControllers(out, { 0, 1, 2 })
	end

	local total = frontCl + rearCl

	out[#out + 1] = ""

	if total > 0.0001 then
		out[#out + 1] = string.format("; Aero balance %.1f%% front, %.3f total ClA against %.3f CdA",
				100 * frontCl / total, total, dragArea)
	else
		out[#out + 1] = string.format("; No net downforce. %.3f CdA.", dragArea)
	end

	return JoinLines(out), CACExporter.BuildAeroUnitLut(), extraLuts
end


------------------------------------------------------------------------------------
-- ui/ui_car.json
------------------------------------------------------------------------------------

-- Joins with a separator rather than line endings, for JSON arrays
local function JoinList(list, separator)
	local text = ""

	for i = 1, #list do
		if i > 1 then
			text = text .. separator
		end

		text = text .. list[i]
	end

	return text
end


local function JsonString(value)
	if value == nil then
		return "\"\""
	end

	local text = tostring(value)

	text = string.gsub(text, "\\", "\\\\")
	text = string.gsub(text, "\"", "\\\"")
	text = string.gsub(text, "\r", " ")
	text = string.gsub(text, "\n", " ")
	text = string.gsub(text, "\t", " ")

	return "\"" .. text .. "\""
end


-- Turns TyreType_SemiSlick_Name into "Semi Slick" for a tag. Only used for display, so
-- a token it does not recognise passes through unchanged rather than being dropped.
local function PrettyToken(token, prefix)
	if type(token) ~= "string" then
		return nil
	end

	local text = string.gsub(token, "^" .. prefix, "")
	text = string.gsub(text, "_Name$", "")
	text = string.gsub(text, "_", " ")

	if text == "" then
		return nil
	end

	return text
end


--WHAT IS FORCING AIR IN, read from where Automation actually keeps it.
--
--This looked for ModelInfo.AspirationType.Name and got nil on every boosted engine, which
--the fallback then guessed as a turbo - so the first supercharged car exported came out
--classified, tagged and SOUNDING like a turbocharged one. The field is not missing; it is
--only present when the answer is "none":
--
--  naturally aspirated  AspirationType.Name = Aspiration_Natural_Name
--                       AspirationItemOption_1 and _2 = NoOption_Name
--  supercharged         AspirationType absent
--                       AspirationItemOption_1.Name = Supercharger_Roots_Name
--  turbocharged         AspirationType absent
--                       AspirationItemOption_1.Name = Turbo_Standard_Geometry_Name
--
--So the CHARGER SLOTS are the real answer and AspirationType never needed reading. There
--are two of them because twincharging is a supercharger in one and a turbo in the other,
--which is why both are checked rather than just the first.
--
--Matched on "Supercharger" and "Turbo" in full: "Super" alone also appears in unrelated
--names elsewhere in the API, and a substring that loose is how this went wrong once already.
local function ChargerKind(modelInfo)
	local names = {}

	for slot = 1, 2 do
		local item = Sub(modelInfo, string.format("AspirationItemOption_%d", slot))
		local name = Sub(item, "Name")

		if type(name) == "string" then
			names[#names + 1] = name
		end
	end

	local joined = table.concat(names, " ")

	--THE TYPE COLUMN ITSELF, which is what Automation's aspiration screen actually asks. It
	--has six entries - Naturally Aspirated, Supercharger, Turbocharger, Sequential Turbo,
	--Compound Turbo, Twincharged - and reading it directly is both simpler and better than
	--inferring the answer from which option slots are filled.
	--
	--It was not read before because it LOOKED absent on every boosted engine. That was the
	--API dump being truncated at 800 entries, not the field being missing: a twin-turbo V6
	--carries `Aspiration_Turbo_Name` here, along with IsTurbo and IsForcedInduction.
	--
	--SEQUENTIAL AND COMPOUND were invisible before this and fell through as plain turbos.
	--They are still driven as turbos - AC has one turbo model and the measured boost curve
	--already carries their shape - but they are now named correctly, which the tag and the
	--report need, and which is what any future handling would key off.
	local typeName = tostring(Sub(Sub(modelInfo, "AspirationType"), "Name") or "")
	local both = joined .. " " .. typeName

	local super = string.find(both, "Supercharger", 1, true) ~= nil
	local turbo = string.find(both, "Turbo", 1, true) ~= nil

	if string.find(typeName, "Twincharg", 1, true) ~= nil then
		super, turbo = true, true
	end

	--WHICH KIND OF BLOWER, because they do not sound remotely alike and treating them all as
	--a Roots was a stated shortcut rather than a finding:
	--
	--  Roots        two lobed rotors pushing air in slugs. Low and buzzy - the lobes passing
	--               are the note, and there are only a few of them per turn.
	--  Twin-screw   helical rotors that also COMPRESS internally rather than just shifting
	--               air. Higher and much purer than a Roots, and the reason these are the
	--               ones people describe as whining.
	--  Centrifugal  an impeller, which is a turbo's compressor driven by a belt instead of
	--               exhaust. So it whistles like one, several kHz up, and its boost climbs
	--               with the square of rpm rather than staying flat.
	--
	--Returned as a fourth value so the sound can pick a sample; nothing else needs it. An
	--unrecognised blower falls back to Roots, which is the most common and was the only
	--behaviour before this.
	local blower = nil

	if super then
		blower = "roots"

		if string.find(joined, "Centrifugal", 1, true) ~= nil then
			blower = "centrifugal"
		elseif string.find(joined, "Screw", 1, true) ~= nil then
			blower = "screw"
		end
	end

	--Named before the plain turbo test below, because both of these ARE turbos and would
	--otherwise be swallowed by it.
	if string.find(typeName, "Sequential", 1, true) ~= nil then
		return "sequential", "two turbos handing over, small one first", both, nil
	elseif string.find(typeName, "Compound", 1, true) ~= nil then
		return "compound", "one turbo feeding another", both, nil
	end

	if super and turbo then
		return "twincharged", "a supercharger and a turbo", both, blower
	elseif super then
		return "supercharger", "belt driven, so it whines with rpm", both, blower
	elseif turbo then
		return "turbo", "exhaust driven, so it follows boost", both, nil
	end

	--BOOST WITH NEITHER SLOT NAMING A CHARGER. Only reachable if Automation adds a kind
	--this does not know, so it is reported verbatim rather than guessed at silently.
	--FOUR VALUES ON EVERY PATH. This one returned three, so a caller unpacking the blower got
	--one fewer than it asked for on exactly the cars that take this branch.
	return nil, string.format("unrecognised aspiration %q", both), both, nil
end


--WHAT AUTOMATION MEASURED ABOUT THE CHARGER, in one place so it can be run outside the game.
--
--Every one of these reads a field that DOES NOT EXIST on a naturally aspirated car -
--Results.Turbo_1 is simply absent - so all of them lean on Sub returning nil for a missing
--parent rather than raising. That is safe, but "safe by inspection" is what the aspiration
--bug was too, so it is checked against every real dump on the machine instead.
local function ChargerFacts(modelInfo)
	local results = Sub(modelInfo, "Results")
	local turbo1 = Sub(results, "Turbo_1")
	local bearing = Sub(modelInfo, "AspirationItemSubOption_1")

	return {
		chargerRpm = NumberOr(Sub(turbo1, "SuperchargerRPMMax"), 0),
		engineRpm = NumberOr(Sub(results, "MaxRPM"), 0),
		ratio = NumberOr(Sub(turbo1, "MaxPressureRatioAtMaxRPM"), 0),
		trim = NumberOr(Sub(turbo1, "CompressorTrim"), 0),
		surge = NumberOr(Sub(turbo1, "StressSurge"), 0),
		size = NumberOr(Sub(modelInfo, "ChargerSize_1"), 0),
		--ON ModelInfo, NOT ON ITS Results. Read from the wrong one it silently returned
		--zero, and the first batch to carry this field recorded 0.000 litres for every car.
		capacity = NumberOr(Sub(modelInfo, "Capacity"), 0),
		vgt = Sub(turbo1, "IsVGT") == true,
		--THE ACTUAL NUMBER OF TURBOS, which Automation offers as 1, 2 or 4 in its own column.
		--This was read from Results.Turbo_2.IsValid, which is FALSE on a confirmed twin-turbo
		--V6 - that flag means a second aspiration ITEM, which is why only the twincharged car
		--ever set it.
		turbos = NumberOr(Sub(Sub(modelInfo, "AspirationSetup"), "TurboCount"), 0),
		setupName = tostring(Sub(Sub(modelInfo, "AspirationSetup"), "Name") or "unknown"),
		twin = Sub(Sub(results, "Turbo_2"), "IsValid") == true,
		bearing = string.lower(tostring(Sub(bearing, "BearingType") or "unknown")),
	}
end


--Exposed so they can be run against real API dumps outside the game - see the aspiration
--check in tools. The classification was wrong for a year of exports and nothing caught it,
--because the only way to see the answer was to export a car and read the file it wrote.
CACExporter.ChargerKind = ChargerKind
CACExporter.ChargerFacts = ChargerFacts

--Exposed for the same reason: the CVT expansion is arithmetic with an easy off-by-one in it,
--and checking it needs no car - see the gearbox check in tools.
CACExporter.CvtRatios = CvtRatios

--And the toe conversion, because TWO files have to agree on it: the base in suspensions.ini
--and the slider range in setup.ini. They disagreed for a day - the base was corrected and the
--slider was not - and since AC restores the last setup on load, the slider is what the car
--actually ran on, so the fix appeared to do nothing.
CACExporter.ToeOut = ToeOut


--HOW FAR THE CAR GOES ON A LITRE, at racing pace. ONE ANSWER, TWO READERS.
--
--`fuel_cons.ini` tells AC how much fuel a race needs and `ui_car.json`'s `range` tells the player
--how far a tank goes; they are the same number and must not be worked out twice. This used to sit
--inline in the file writer, which was fine while nothing else wanted it.
--
--AUTOMATION'S FIGURE IS A ROAD CYCLE and AC's is a car being raced, which are not the same. Read
--straight through, a GT3 came out at 6.1 km per litre against a stock fleet running 1.61 to 2.21
--with a median of 1.95. Three times too economical is not a rounding error: it is what tells a
--player how much fuel to put in, and being wrong the optimistic way strands the car. So the road
--figure is divided by a track-pace factor chosen to land a normal car in the fleet's own range.
--It is one constant and an estimate for a UI, not physics - AC burns fuel from the engine's own
--output, not from this.
TRACK_PACE_FACTOR = 3.0

function FuelKmPerLitre(CarCalculator)
	local economy = NumberOr(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
		"Results"), "Economy"), 0)

	if economy <= 0.01 then
		return 0
	end

	return 100.0 / economy / TRACK_PACE_FACTOR
end


function CACExporter.BuildUiCarJson(CarCalculator)
	local CarInfo = Sub(CarCalculator, "CarInfo")
	local TrimInfo = Sub(CarInfo, "TrimInfo")
	local Results = Sub(TrimInfo, "Results")
	local ModelInfo = Sub(Sub(TrimInfo, "EngineInfo"), "ModelInfo")
	local EngineResults = Sub(ModelInfo, "Results")

	local platformName = Sub(Sub(CarInfo, "PlatformInfo"), "Name")
	local trimName = Sub(TrimInfo, "Name")

	local carName = tostring(platformName) .. " " .. tostring(trimName)

	local peakPowerKw = NumberOr(Sub(EngineResults, "PeakPower"), 0)
	local peakTorque = NumberOr(Sub(EngineResults, "PeakTorque"), 0)
	local weight = NumberOr(Sub(Results, "Weight"), 0)
	local topSpeed = NumberOr(Sub(Results, "TopSpeed"), 0)
	local hundredTime = NumberOr(Sub(Results, "HundredTime"), 0)

	local bhp = peakPowerKw * 1000 / WATTS_PER_BHP

	--THE CAR PAGE MUST DESCRIBE THE CAR THAT WAS BUILT. On an electric car the engine's peak
	--torque is not the motor's - the motor makes far more of it, and lower down - so quoting
	--Automation's figure would put a number on the page that nothing in the car agrees with.
	--Peak POWER needs no such treatment: the conversion preserves it, which is exactly why it
	--was chosen as the figure to preserve.
	local motor = nil

	if CarIsElectric(CarCalculator) then
		motor = CACExporter.ElectricMotor(EngineResults)

		if type(motor) == "table" then
			peakTorque = motor.peakTorque
		end
	end

	-- Tags. AC shows these as filter chips, so they are worth populating properly.
	local tags = {}

	tags[#tags + 1] = JsonString("automation")

	--So the car can be found as one. AC shows tags as filter chips on the car list.
	if type(motor) == "table" then
		tags[#tags + 1] = JsonString("electric")
	end

	--The same answer drivetrain.ini gets - see DriveTypeOf, which a locked 4x4 needs
	local drivenTraction = DriveTypeOf(Sub(TrimInfo, "Gearbox"), CarCalculator)

	if drivenTraction == "FWD" then
		tags[#tags + 1] = JsonString("fwd")
	elseif drivenTraction == "AWD" then
		tags[#tags + 1] = JsonString("awd")
	elseif drivenTraction == "RWD" then
		tags[#tags + 1] = JsonString("rwd")
	end

	local year = Sub(Sub(Sub(TrimInfo, "Time"), "Date"), "Year")

	if IsNumber(year) then
		tags[#tags + 1] = JsonString(string.format("%d", year))
	end

	local peakBoost = NumberOr(Sub(EngineResults, "PeakBoost"), 0)

	--THE TAG FOLLOWS WHAT IT ACTUALLY IS. Every boosted car used to be tagged "turbo",
	--supercharged ones included, because PeakBoost was the only thing being read.
	--
	--AND AN ELECTRIC CAR IS NEITHER. Automation still models the combustion engine underneath a
	--`!ev!` car, so `PeakBoost` reads whatever that engine's turbo made and the car came out of
	--the exporter tagged "electric" and "turbo" at once. Neither tag applies to a motor: there is
	--nothing aspirating and nothing to aspirate it with, so the whole question is skipped rather
	--than answered with "naturally aspirated", which would be just as untrue.
	if CarIsElectric(CarCalculator) then
		--nothing to add; the "electric" tag above already says what drives this car
	elseif peakBoost > 0.01 then
		local kind = ChargerKind(ModelInfo)

		if kind == "twincharged" then
			tags[#tags + 1] = JsonString("twincharged")
		elseif kind == "supercharger" then
			tags[#tags + 1] = JsonString("supercharged")
		else
			tags[#tags + 1] = JsonString("turbo")
		end
	else
		tags[#tags + 1] = JsonString("naturally aspirated")
	end

	local compound = PrettyToken(Sub(Sub(TrimInfo, "Tyres"), "Name"), "TyreType_")

	if compound ~= nil then
		tags[#tags + 1] = JsonString(compound)
	end

	-- Class. AC only really distinguishes street from race, and the interior choice is
	-- the clearest signal Automation gives about which one a trim is.
	local interior = Sub(Sub(TrimInfo, "Interior"), "Name")
	local class = "street"

	if type(interior) == "string" then
		local lowered = string.lower(interior)
		local _, raceCount = string.gsub(lowered, "race", "")
		local _, trackCount = string.gsub(lowered, "track", "")

		if raceCount + trackCount > 0 then
			class = "race"
		end
	end

	-- Power and torque curves for the UI graph. Same source as power.lut, in the units
	-- AC's car page labels its axes with.
	--UE4Curves hangs off the engine's Results, not off ModelInfo itself
	local curves = Sub(EngineResults, "UE4Curves")
	local rpm = Sub(curves, "RPM")
	local torque = Sub(curves, "Torque")

	local torquePoints = {}
	local powerPoints = {}

	--An electric car's graph is the MOTOR's, from the same curve written to power.lut, so the
	--page and the physics cannot disagree.
	if type(motor) == "table" then
		local lut = CACExporter.ElectricMotorPoints(motor)

		for i = 1, #lut do
			local pointBhp = lut[i][2] * lut[i][1] * RADIANS_PER_RPM / WATTS_PER_BHP

			torquePoints[#torquePoints + 1] =
				string.format("[\"%.0f\",\"%.1f\"]", lut[i][1], lut[i][2])
			powerPoints[#powerPoints + 1] =
				string.format("[\"%.0f\",\"%.1f\"]", lut[i][1], pointBhp)
		end
	elseif type(rpm) == "table" and type(torque) == "table" then
		local pointCount = #rpm

		if #torque < pointCount then
			pointCount = #torque
		end

		for i = 1, pointCount do
			if IsNumber(rpm[i]) and IsNumber(torque[i]) then
				local pointBhp = torque[i] * rpm[i] * RADIANS_PER_RPM / WATTS_PER_BHP

				torquePoints[#torquePoints + 1] = string.format("[\"%.0f\",\"%.1f\"]", rpm[i], torque[i])
				powerPoints[#powerPoints + 1] = string.format("[\"%.0f\",\"%.1f\"]", rpm[i], pointBhp)
			end
		end
	end

	local description = string.format(
			"%s, exported from Automation. %.0f bhp, %.0f Nm, %.0f kg, %.0f km/h.",
			carName, bhp, peakTorque, weight, topSpeed)

	local out = {}

	out[#out + 1] = "{"
	out[#out + 1] = "  \"name\": " .. JsonString(carName) .. ","

	-- The manufacturer is not in the Lua's CarInfo at all - only the DLL sees it, as the
	-- leading part of the full car name. It substitutes it for this token on the way out.
	out[#out + 1] = "  \"brand\": \"@@BRAND:" .. tostring(platformName) .. "@@\","
	out[#out + 1] = "  \"country\": \"\","

	if IsNumber(year) then
		out[#out + 1] = string.format("  \"year\": %d,", year)
	end

	out[#out + 1] = "  \"class\": " .. JsonString(class) .. ","
	out[#out + 1] = "  \"tags\": [" .. JoinList(tags, ", ") .. "],"
	out[#out + 1] = "  \"description\": " .. JsonString(description) .. ","
	out[#out + 1] = "  \"specs\": {"
	out[#out + 1] = string.format("    \"bhp\": \"%.0f bhp\",", bhp)
	out[#out + 1] = string.format("    \"torque\": \"%.0f Nm\",", peakTorque)
	out[#out + 1] = string.format("    \"weight\": \"%.0f kg\",", weight)
	out[#out + 1] = string.format("    \"topspeed\": \"%.0f km/h\",", topSpeed)
	out[#out + 1] = string.format("    \"acceleration\": \"%.1f s 0-100\",", hundredTime)

	if bhp > 0.01 then
		out[#out + 1] = string.format("    \"pwratio\": \"%.2f kg/bhp\",", weight / bhp)
	else
		out[#out + 1] = "    \"pwratio\": \"\","
	end

	--HOW FAR IT GOES ON A TANK, which Content Manager shows on the car page and which used to
	--be a hardcoded zero.
	--
	--The consumption is this script's own - the same figure fuel_cons.ini is written from - but
	--the TANK is measured by the DLL from the body and never reaches here, so the multiplication
	--has to happen on that side. The consumption travels inside the token.
	out[#out + 1] = string.format("    \"range\": @@RANGE:%.4f@@", FuelKmPerLitre(CarCalculator))
	out[#out + 1] = "  },"
	out[#out + 1] = "  \"torqueCurve\": [" .. JoinList(torquePoints, ",") .. "],"
	out[#out + 1] = "  \"powerCurve\": [" .. JoinList(powerPoints, ",") .. "],"
	out[#out + 1] = "  \"author\": \"Automation Assetto Corsa exporter\","
	out[#out + 1] = "  \"version\": \"1.0\","
	out[#out + 1] = "  \"url\": \"\""
	out[#out + 1] = "}"

	return JoinLines(out)
end


------------------------------------------------------------------------------------
-- colliders.ini, ai.ini and setup.ini
------------------------------------------------------------------------------------

-- Kunos' own advice in colliders.ini is to use a single box running "from the front
-- tyres to the rear tyres", which is exactly the span Automation gives us. This box is
-- only for the car's underside against kerbs and asphalt - the 3D model handles
-- everything else - so it is a thin slab at floor level between the axles.
function CACExporter.BuildCollidersIni(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")

	local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local dynamicCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)

	if type(carParameters) ~= "table" then
		return nil
	end

	local wheelbase = NumberOr(Sub(carParameters, "length"), 2.5)
	local hCG = CentreOfGravityHeight(CarCalculator)
	local lF = NumberOr(Sub(dynamicCG, "l_f"), wheelbase * 0.5)
	local lR = NumberOr(Sub(dynamicCG, "l_r"), wheelbase - lF)

	local rideHeight = NumberOr(Sub(Sub(TrimInfo, "SuspensionDetails"), "RideHeight"), 12) * 0.01

	local frontTrack = NumberOr(Sub(carParameters, "FrontTrackWidth"), 1.4)
	local rearTrack = NumberOr(Sub(carParameters, "RearTrackWidth"), 1.4)

	local narrowestTrack = frontTrack

	if rearTrack < narrowestTrack then
		narrowestTrack = rearTrack
	end

	--Inside the wheels, or the box would catch on kerbs the tyres should be riding over
	local width = narrowestTrack - 0.30

	if width < 0.6 then
		width = 0.6
	end

	local height = 0.10

	--Everything is measured from the centre of gravity. The floor sits the design ride
	--height off the ground while the CG sits h_cg off it, so the underside is that much
	--below the CG, and the box centre is half its own height above the underside.
	local centreY = -(hCG - rideHeight) + height * 0.5
	local centreZ = (lF - lR) * 0.5

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; One box from axle to axle, for the underside against kerbs and asphalt."
	out[#out + 1] = "; Everything is relative to the centre of gravity."
	out[#out + 1] = ""
	out[#out + 1] = "[COLLIDER_0]"
	out[#out + 1] = string.format("CENTRE=%.4f, %.4f, %.4f", 0.0, centreY, centreZ)
	out[#out + 1] = string.format("SIZE=%.4f, %.4f, %.4f", width, height, wheelbase)
	out[#out + 1] = "GROUND_ENABLE=1"

	return JoinLines(out)
end


-- What the AI needs to drive the car. The shift points come off the engine; the rest are
-- handling hints with no Automation equivalent, so they sit at the middle of the range
-- the stock cars use and are nudged by what the car actually is.
function CACExporter.BuildAiIni(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local engineResults = Sub(Sub(Sub(TrimInfo, "EngineInfo"), "ModelInfo"), "Results")

	local limiter = NumberOr(Sub(engineResults, "MaxRPM"), 7000)
	local peakPowerRPM = NumberOr(Sub(engineResults, "PeakPowerRPM"), limiter * 0.85)

	--Shift up a little past peak power, but never into the limiter
	local shiftUp = peakPowerRPM * 1.04

	if shiftUp > limiter * 0.98 then
		shiftUp = limiter * 0.98
	end

	--Percent of the upshift point, in VERSION=4 - see where it is written
	local downPercent = 80

	--AN ELECTRIC CAR SHIFTS ON ITS MOTOR, exactly as the player's auto-shifter does.
	--
	--Everything above reads the ENGINE Automation modelled, which an electric car does not
	--have. The RaceBweb EV's motor revs to 14286, the auto-shifter changes up at 13857, and the
	--AI was changing up at 9800 - the petrol engine's peak. Worse than early: after that shift
	--the 1.7 step dropped the motor to 40% of its ceiling, and the fixed 80% downshift would
	--have put first gear at 132% of it on the way back down.
	--
	--Peak power is the wrong reference for a motor anyway. It holds its power across a broad
	--band above base speed, so the shift that keeps it in that band is the one near the ceiling:
	--0.97 / 1.7 lands it at 57%. So the AI takes BOTH points from the auto-shifter's rule - up
	--at 97%, down at the 35% explained beside ELECTRIC_TORQUE_RPM_FRACTION, which as a share of
	--the upshift point is about 36. A single-gear car never shifts and is unaffected.
	if ElectricGearingMode(CarCalculator) ~= nil then
		local motor = CACExporter.ElectricMotor(engineResults)

		if type(motor) == "table" and NumberOr(motor.maxRpm, 0) > 0 then
			shiftUp = motor.maxRpm * AUTO_SHIFT_UP_FRACTION
			downPercent = 100 * ELECTRIC_TORQUE_RPM_FRACTION * AUTO_SHIFT_DOWN_OF_TORQUE_RPM
				/ AUTO_SHIFT_UP_FRACTION
		end
	end

	--Grippier tyres let the AI lean harder before it decides it is losing the car
	local frontParams = SafeCall(CarCalculator.GetFrontTyreParameters, CarCalculator)
	local grip = NumberOr(Sub(frontParams, "u_xf"), 1.1)

	local slipThreshold = 0.80 + grip * 0.18

	if slipThreshold > 1.10 then
		slipThreshold = 1.10
	elseif slipThreshold < 0.90 then
		slipThreshold = 0.90
	end

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Only the shift points come from the car. The pedal, steering and"
	out[#out + 1] = "; lookahead hints have no Automation equivalent and sit mid-range."
	out[#out + 1] = ""
	out[#out + 1] = "[HEADER]"
	out[#out + 1] = "VERSION=4"
	out[#out + 1] = ""
	out[#out + 1] = "[GEARS]"
	out[#out + 1] = string.format("UP=%.0f", shiftUp)
	--In VERSION=4 the downshift point is a PERCENTAGE of the upshift one, not an rpm. Checked
	--rather than assumed, because 80 rpm would mean the AI never came down a gear at all: all 42
	--VERSION=4 cars in the library write between 60 and 90, and not one writes an rpm - while
	--the older VERSION=2 and 3 files mostly do.
	out[#out + 1] = string.format("DOWN=%.0f", downPercent)
	out[#out + 1] = string.format("SLIP_THRESHOLD=%.2f", slipThreshold)
	--THE SAME CUT AS THE PLAYER'S AUTO-SHIFTER, from GasCutoffTime. This used to give every
	--manual 0.30 s against the player's 0.19 s, so the AI changed gear noticeably slower than
	--a player on the auto-shifter in the same car.
	out[#out + 1] = string.format("GAS_CUTOFF_TIME=%.2f",
		GasCutoffTime(Sub(Sub(Sub(TrimInfo, "Gearbox"), "Type"), "Name")))
	out[#out + 1] = ""
	out[#out + 1] = "[PEDALS]"
	out[#out + 1] = "GASGAIN=3.0"
	out[#out + 1] = "BRAKE_HINT=1.0"
	out[#out + 1] = "TRAIL_HINT=0.8"
	out[#out + 1] = ""
	out[#out + 1] = "[STEER]"
	out[#out + 1] = "STEER_GAIN=1.70"
	out[#out + 1] = ""
	out[#out + 1] = "[LOOKAHEAD]"
	out[#out + 1] = "BASE=20.0"
	out[#out + 1] = "GAS_BRAKE_LOOKAHEAD=1"
	out[#out + 1] = ""
	out[#out + 1] = "[ULTRA_GRIP]"
	out[#out + 1] = "VALUE=1.2"
	out[#out + 1] = ""
	out[#out + 1] = "[PHYSICS_HINTS]"
	--A MULTIPLIER, NOT A SWITCH. This used to be 0 or 1 on a downforce threshold, which treated
	--it as "does this car have aero". Across the 104 library cars that write it, 83 use exactly
	--1.0 - winged or not, the Stingray and the Caparo alike - and the rest sit between 0.75 and
	--1.5 as tuning. Only 2 in the whole library use 0. It scales whatever aero the car has, so
	--1.0 is right for a car with none and for a car with a lot; 0 told the AI to ignore real
	--downforce on 14 of our cars, which is exactly the braking-far-too-early the old comment
	--was trying to prevent.
	out[#out + 1] = "AERO_HINT=1.0"

	return JoinLines(out)
end


------------------------------------------------------------------------------------
-- setup.ini
------------------------------------------------------------------------------------
--
-- Every slider here is built around a value the exporter already wrote, so the car
-- opens in the setup screen sitting on its Automation numbers with room either side.
-- That matters more than usual for this exporter: the differential lock, the wing
-- heights and the tyre class conventions are all modelling choices rather than measured
-- data, and this is what lets them be dialled in on track instead of re-exported.
--
-- GEAR RATIOS ARE ADJUSTABLE, from .rto files written alongside setup.ini - see GearSetup.

local SETUP_TABS = {
	tyres = "TYRES",
	alignment = "ALIGNMENT",
	suspension = "SUSPENSION",
	dampers = "DAMPERS",
	aero = "AERO",
	drivetrain = "DRIVETRAIN",
	generic = "GENERIC"
}


local function SetupEntry(out, key, opts)
	out[#out + 1] = ""
	out[#out + 1] = "[" .. key .. "]"
	out[#out + 1] = string.format("SHOW_CLICKS=%d", NumberOr(opts.showClicks, 0))
	out[#out + 1] = "TAB=" .. opts.tab
	out[#out + 1] = "NAME=" .. opts.name
	out[#out + 1] = string.format("MIN=%s", opts.min)
	out[#out + 1] = string.format("MAX=%s", opts.max)
	out[#out + 1] = string.format("STEP=%s", opts.step)
	out[#out + 1] = string.format("POS_X=%s", opts.posX)
	out[#out + 1] = string.format("POS_Y=%d", opts.posY)

	if opts.help ~= nil then
		out[#out + 1] = "HELP=" .. opts.help
	end
end


-- Writes the same slider for all four corners, or both ends of an axle pair
local function SetupCorners(out, prefix, opts)
	local corners = {
		{ suffix = "LF", label = "LF", posX = 0, row = 0 },
		{ suffix = "RF", label = "RF", posX = 1, row = 0 },
		{ suffix = "LR", label = "LR", posX = 0, row = 1 },
		{ suffix = "RR", label = "RR", posX = 1, row = 1 }
	}

	for i = 1, #corners do
		local corner = corners[i]
		local isFront = corner.row == 0

		SetupEntry(out, prefix .. "_" .. corner.suffix, {
			showClicks = opts.showClicks,
			tab = opts.tab,
			name = opts.name .. " " .. corner.label,
			min = isFront and opts.frontMin or opts.rearMin,
			max = isFront and opts.frontMax or opts.rearMax,
			step = opts.step,
			posX = corner.posX,
			posY = opts.posY + corner.row,
			help = opts.help and ("HELP_" .. corner.suffix .. "_" .. opts.help) or nil
		})
	end
end


-- Rounds to a whole number of steps so a slider's endpoints land on real click positions
local function StepDown(value, step)
	local steps = value / step
	local whole = steps - (steps % 1)

	return whole * step
end


local function StepUp(value, step)
	local steps = value / step

	if steps % 1 > 0 then
		steps = steps - (steps % 1) + 1
	end

	return steps * step
end


--HOW FAR EACH GEAR'S SLIDER REACHES, as a ratio either side of the exported one.
--
--AC's gear sliders do not take a MIN/MAX/STEP like every other setting: each points at an .rto
--file listing the ratios it may choose from, one `name|ratio` per line. Across 58 installed cars
--that ship them, 83 use one shared `ratios.rto` and about sixteen give every gear its own
--`1st.rto`, `2nd.rto`... - which is the form used here, because a shared list wide enough for first
--gear and top gear alike has either too few steps for each or far too many to click through.
--
--Two per cent a step, twelve each way, so every gear can go about 27 per cent shorter or taller:
--past where the next gear begins on a close-ratio box, and still one small click at a time. The
--final drive gets the same twelve steps at two and a half per cent, since one change there moves
--every gear together.
--
--THE EXPORTED RATIO IS ALWAYS ON THE LIST, EXACTLY. The steps are built outward from it rather
--than laid on a round grid, so the slider opens on the car's own gearing and not on the nearest
--round number to it.
local GEAR_STEP = 1.02
local FINAL_STEP = 1.025
local GEAR_STEPS_EACH_WAY = 12
local GEAR_NAMES = { "First", "Second", "Third", "Fourth", "Fifth", "Sixth", "Seventh", "Eighth",
	"Ninth", "Tenth" }

local function RatioList(centre, step)
	local lines = {}

	--Shortest (numerically largest) first, as the stock files list them
	for i = GEAR_STEPS_EACH_WAY, -GEAR_STEPS_EACH_WAY, -1 do
		local ratio = centre * step ^ i
		lines[#lines + 1] = string.format("%.3f|%.4f", ratio, ratio)
	end

	return JoinLines(lines)
end


--The gear and final-drive sliders, written into `out`, and the .rto files they name.
--
--NOT ON A CVT. Its gears are the fourteen steps this exporter invented to approximate a
--continuous ratio, so a slider per step would be fourteen settings for one thing the car does not
--really have - and moving one would put a lump in a sweep that is meant to be smooth. The final
--drive still moves the whole range, so that one is kept.
local function GearSetup(out)
	if type(GEARING.ratios) ~= "table" or not IsNumber(GEARING.final) then
		return {}
	end

	local files = {}
	local row = 0

	if not GEARING.cvt then
		for i = 1, #GEARING.ratios do
			local name = string.format("gear%d.rto", i)

			files[name] = RatioList(GEARING.ratios[i], GEAR_STEP)

			out[#out + 1] = ""
			out[#out + 1] = string.format("[GEAR_%d]", i)
			out[#out + 1] = "RATIOS=" .. name
			out[#out + 1] = "NAME=" .. (GEAR_NAMES[i] or string.format("Gear %d", i)) .. " Gear"
			out[#out + 1] = "POS_X=0.5"
			out[#out + 1] = string.format("POS_Y=%d", row)
			out[#out + 1] = "HELP=HELP_REAR_GEAR"
			row = row + 1
		end
	end

	files["final.rto"] = RatioList(GEARING.final, FINAL_STEP)

	out[#out + 1] = ""
	out[#out + 1] = "[FINAL_GEAR_RATIO]"
	out[#out + 1] = "RATIOS=final.rto"
	out[#out + 1] = "NAME=Final Gear Ratio"
	out[#out + 1] = "POS_X=0.5"
	out[#out + 1] = string.format("POS_Y=%d", row)
	out[#out + 1] = "HELP=HELP_REAR_GEAR"

	return files
end


function CACExporter.BuildSetupIni(CarCalculator)
	local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
	local SuspensionDetails = Sub(TrimInfo, "SuspensionDetails")

	local frontSetup = Sub(SuspensionDetails, "Front")
	local rearSetup = Sub(SuspensionDetails, "Rear")

	local caseA = Sub(Sub(TrimInfo, "CachedSuspension"), "CaseA")
	local GearboxInfo = Sub(TrimInfo, "Gearbox")

	local out = {}

	out[#out + 1] = "; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION
	out[#out + 1] = "; Every range is built around the value the exporter wrote, so the car"
	out[#out + 1] = "; starts on its Automation numbers with room to move either side."
	out[#out + 1] = ""
	out[#out + 1] = "[DISPLAY_METHOD]"
	out[#out + 1] = "SHOW_CLICKS=0"
	out[#out + 1] = ""
	out[#out + 1] = "[GEARS]"
	out[#out + 1] = "USE_GEARSET=0"

	local ratioFiles = GearSetup(out)

	------------------------------------------------------------------
	-- Tyres
	------------------------------------------------------------------
	local frontParams = SafeCall(CarCalculator.GetFrontTyreParameters, CarCalculator)
	local rearParams = SafeCall(CarCalculator.GetRearTyreParameters, CarCalculator)

	--Resolved exactly the way BuildTyresIni does it - ResolveCompound, TYRE_BASE and
	--AxlePressure are all file-level locals in the block above - so the slider opens on
	--precisely the pressure that was written rather than on a second guess at it.
	local compound = ResolveCompound(Sub(Sub(TrimInfo, "Tyres"), "Name"))
	local tyreBase = TYRE_BASE[compound.base]
	local basePressure = tyreBase.pressureStatic + NumberOr(compound.pressureOffset, 0)

	local TyreDetails = Sub(TrimInfo, "TyreDetails")
	local frontWidthMm = NumberOr(Sub(Sub(TyreDetails, "Front"), "Width"), 205)
	local rearWidthMm = NumberOr(Sub(Sub(TyreDetails, "Rear"), "Width"), 205)

	local frontPressure = AxlePressure(frontParams, frontWidthMm, basePressure)
	local rearPressure = AxlePressure(rearParams, rearWidthMm, basePressure)

	SetupCorners(out, "PRESSURE", {
		tab = SETUP_TABS.tyres, name = "Pressure", step = 1, posY = 0, help = "PRESSURE",
		frontMin = StepDown(frontPressure - 8, 1), frontMax = StepUp(frontPressure + 12, 1),
		rearMin = StepDown(rearPressure - 8, 1), rearMax = StepUp(rearPressure + 12, 1)
	})

	------------------------------------------------------------------
	-- Alignment
	------------------------------------------------------------------
	local frontCamber = NumberOr(Sub(frontSetup, "Camber"), -1.5)
	local rearCamber = NumberOr(Sub(rearSetup, "Camber"), -1.5)

	SetupCorners(out, "CAMBER", {
		showClicks = 0, tab = SETUP_TABS.alignment, name = "Camber", step = 0.1,
		posY = 0, help = "CAMBER",
		frontMin = string.format("%.1f", frontCamber - 3.0),
		frontMax = string.format("%.1f", frontCamber + 2.0),
		rearMin = string.format("%.1f", rearCamber - 3.0),
		rearMax = string.format("%.1f", rearCamber + 2.0)
	})

	--THE RANGE IS BUILT AROUND THE CAR'S OWN TOE, not fixed. A truck wrote TOE_OUT=0.00175
	--against the old fixed +/-80 and its slider sat hard against the stop with no adjustment
	--left; the Longtail's -0.00349 was outside the other end.
	--
	--THE SLIDER COUNTS TOE_OUT, NOT RADIANS, and this is the same mistake as the base value
	--rather than a second one. It was 50000 "clicks per radian", fitted while TOE_OUT was
	--believed to be an angle - so the range went on re-applying the four-times error even
	--after the base was corrected, and since AC restores the last setup on load, THE SLIDER IS
	--WHAT THE CAR ACTUALLY RUNS ON. Fixing the base alone changed nothing a driver could feel.
	--
	--100000 is measured rather than fitted: every car whose setup range must bracket its own
	--base toe answers the question directly, and across 37 such axles the median is exactly
	--100000 with 78% inside a factor of two. It is also a round number, which a scale of
	--1e-5 per click would be.
	--
	--Routed through ToeOut so the range and the base can never disagree again - that function
	--already flips toe-in to toe-out, so there is no negation here.
	--
	--Span of 140 clicks, which is the median of the stock ranges, centred on the car's figure.
	--At this scale that is about a third of a degree of adjustment either way, which matches
	--what the stock ranges span.
	local TOE_CLICKS_PER_UNIT = 100000

	local frontToeClicks = ToeOut(NumberOr(Sub(frontSetup, "Toe"), 0)) * TOE_CLICKS_PER_UNIT
	local rearToeClicks = ToeOut(NumberOr(Sub(rearSetup, "Toe"), 0)) * TOE_CLICKS_PER_UNIT

	SetupCorners(out, "TOE_OUT", {
		showClicks = 2, tab = SETUP_TABS.alignment, name = "Toe", step = 10,
		posY = 2, help = "TOE",
		frontMin = StepDown(frontToeClicks - 70, 10),
		frontMax = StepUp(frontToeClicks + 70, 10),
		rearMin = StepDown(rearToeClicks - 70, 10),
		rearMax = StepUp(rearToeClicks + 70, 10)
	})

	------------------------------------------------------------------
	-- Suspension
	------------------------------------------------------------------
	--WHEEL rates, because that is what suspensions.ini carries and what the slider is even
	--called. Built from the raw spring stiffness these ranges sat at 1/2.31 of the written
	--value and would have pinned, exactly as the dampers did.
	local frontSpring = WheelRate(Sub(frontSetup, "SpringStiffness"))
	local rearSpring = WheelRate(Sub(rearSetup, "SpringStiffness"))

	--THE SETUP SCREEN DOES NOT USE THE SAME UNITS AS suspensions.ini. Two keys differ,
	--and both were written in physics units at first, with spectacular results:
	--  SPRING_RATE is N/mm here, so 26000 N/m is 26. Writing 26000 asked AC for a spring
	--  of 26 MILLION N/m, and moving the slider launched the car off the map.
	--  ROD_LENGTH is in tenths of a millimetre, so 0.05 m is 500. Writing 0.05 asked for
	--  a rod five microns long.
	--Everything else - dampers, ARB, camber, pressure, fuel, brake bias - really is in the
	--same units as the physics files. Verified against the MX5 Cup, whose 51000 N/m spring
	--and 0.025 m rod appear in its setup as 37-58 and 150-400.
	local frontSpringSetup = frontSpring / 1000
	local rearSpringSetup = rearSpring / 1000

	SetupCorners(out, "SPRING_RATE", {
		tab = SETUP_TABS.suspension, name = "Wheel rate", step = 1, posY = 0, help = "WHEELRATE",
		frontMin = StepDown(frontSpringSetup * 0.6, 1), frontMax = StepUp(frontSpringSetup * 1.6, 1),
		rearMin = StepDown(rearSpringSetup * 0.6, 1), rearMax = StepUp(rearSpringSetup * 1.6, 1)
	})

	--Tenths of a millimetre, spanning a FIXED distance either side of the rod suspensions.ini
	--carries - not a fraction of it.
	--
	--A MULTIPLICATIVE RANGE IS WRONG FOR AN OFFSET. 0.6x to 1.6x of a 0.05 m rod is 0.030 to
	--0.080, which is twenty millimetres of lowering and no more, and it shrinks further on a car
	--with a shorter rod. Ride height is not a magnitude to scale: zero is a real setting and ten
	--of the sixty-four installed cars that carry this slider allow a NEGATIVE rod.
	--
	--Twenty millimetres was not enough to measure with, let alone drive with. Asked to wind three
	--cars down until they sat right, all three ended up against the stop - so "about 20 mm too
	--high" turned out to be the length of the slider rather than anything about the car, and two
	--rules were fitted to it before the screenshot showed the bar hard against the left edge.
	--
	--A hundred millimetres each way. The value suspensions.ini wrote is still inside it, which is
	--the one hard requirement: outside it, AC clamps to an end and the height is wrong whatever
	--the exporter asked for.
	local ROD_RANGE = 1000

	--AND A FLOOR, BECAUSE THE RANGE WENT NEGATIVE. A hundred millimetres below a rod of
	--36 mm is -64 mm, and eleven of the fifteen cars exported so far shipped a Height slider
	--whose minimum was a NEGATIVE pushrod length - down to -85 mm on the GR3. There is no
	--such thing as a rod shorter than nothing; what AC does with one is undefined, and the
	--slider offered it as an ordinary setting.
	--
	--One tenth of a millimetre, which is one step of this slider and the smallest positive
	--value it can express. The stock fleet's own rods run 1 mm to 70 mm, so this is below
	--anything anyone uses while still being a length.
	--
	--Only the BOTTOM is clamped. The top is free: a rod longer than the car needs is a car
	--jacked up, which is silly but well defined, and clamping it would narrow the range for
	--the soft cars that legitimately sit on a 120 mm rod.
	local ROD_MINIMUM = 1

	local frontRod = ROD_LENGTH_METRES.FRONT * 10000
	local rearRod = ROD_LENGTH_METRES.REAR * 10000

	local frontRodMin = StepDown(frontRod - ROD_RANGE, 10)
	local rearRodMin = StepDown(rearRod - ROD_RANGE, 10)

	if frontRodMin < ROD_MINIMUM then
		frontRodMin = ROD_MINIMUM
	end

	if rearRodMin < ROD_MINIMUM then
		rearRodMin = ROD_MINIMUM
	end

	SetupCorners(out, "ROD_LENGTH", {
		showClicks = 2, tab = SETUP_TABS.suspension, name = "Height", step = 10,
		posY = 2, help = "RODLENGTH",
		frontMin = frontRodMin, frontMax = StepUp(frontRod + ROD_RANGE, 10),
		rearMin = rearRodMin, rearMax = StepUp(rearRod + ROD_RANGE, 10)
	})

	--THE SAME HELPER THE WRITER USES, so the range cannot centre on a different number than the
	--car runs. On a torsion beam the written figure includes the beam, and a slider built from
	--the bar alone would open well below the car's own setting.
	local frontARB, frontBeam, frontTwist = CACExporter.AxleARB(CarCalculator, "Front")
	local rearARB, rearBeam, rearTwist = CACExporter.AxleARB(CarCalculator, "Rear")

	--THE RANGE TRAVELS AS THE SAME TOKEN THE VALUE DOES. Both ends are the written figure
	--times 0.4 and 2.0, and the DLL applies that to whatever the measured track produced - so
	--a car whose bar is re-sized keeps its slider centred on it. Building the range from the
	--script's number while the car ran the DLL's is exactly how the toe slider went wrong.
	if frontARB > 0 then
		SetupEntry(out, "ARB_FRONT", {
			tab = SETUP_TABS.suspension, name = "ARB Front",
			min = ArbToken("FRONT", StepDown(frontARB * 0.4, 100), frontTwist, frontBeam, 0.4, -100),
			max = ArbToken("FRONT", StepUp(frontARB * 2.0, 100), frontTwist, frontBeam, 2.0, 100),
			step = 100, posX = 0.5, posY = 4, help = "HELP_FRONT_ARB"
		})
	end

	if rearARB > 0 then
		SetupEntry(out, "ARB_REAR", {
			tab = SETUP_TABS.suspension, name = "ARB Rear",
			min = ArbToken("REAR", StepDown(rearARB * 0.4, 100), rearTwist, rearBeam, 0.4, -100),
			max = ArbToken("REAR", StepUp(rearARB * 2.0, 100), rearTwist, rearBeam, 2.0, 100),
			step = 100, posX = 0.5, posY = 5, help = "HELP_REAR_ARB"
		})
	end

	------------------------------------------------------------------
	-- Dampers
	------------------------------------------------------------------
	--THE SAME INPUTS suspensions.ini was written from - see DamperInputs
	local damping = DamperInputs(CarCalculator)
	local frontDamper = damping.frontRate
	local rearDamper = damping.rearRate

	--CENTRE THE RANGE ON WHAT WAS ACTUALLY WRITTEN, not on Automation's raw figure. The value
	--in suspensions.ini goes through the bump/rebound split AND the damping-ratio scale, and
	--the range did not, so the sliders came out pinned at maximum - a Longtail wrote 2558
	--against a ceiling of 2300. Same helpers as the writer, so the two cannot disagree.
	--WHEEL rates, because that is what suspensions.ini carries and what the slider is even
	--called. Built from the raw spring stiffness these ranges sat at 1/2.31 of the written
	--value and would have pinned, exactly as the dampers did.
	local frontSpring = WheelRate(Sub(frontSetup, "SpringStiffness"))
	local rearSpring = WheelRate(Sub(rearSetup, "SpringStiffness"))

	local setupFrontN = damping.frontN
	local setupRearN = damping.rearN

	frontDamper = frontDamper * 0.8
		* DamperScale(frontSpring, setupFrontN, frontDamper * 0.8, frontDamper * 1.2)
	rearDamper = rearDamper * 0.8
		* DamperScale(rearSpring, setupRearN, rearDamper * 0.8, rearDamper * 1.2)

	SetupCorners(out, "DAMP_BUMP", {
		tab = SETUP_TABS.dampers, name = "Bump", step = 100, posY = 0, help = "DAMP_BUMP",
		frontMin = StepDown(frontDamper * 0.4, 100), frontMax = StepUp(frontDamper * 1.4, 100),
		rearMin = StepDown(rearDamper * 0.4, 100), rearMax = StepUp(rearDamper * 1.4, 100)
	})

	SetupCorners(out, "DAMP_REBOUND", {
		tab = SETUP_TABS.dampers, name = "Rebound", step = 100, posY = 2, help = "DAMP_REBOUND",
		frontMin = StepDown(frontDamper * 0.6, 100), frontMax = StepUp(frontDamper * 2.1, 100),
		rearMin = StepDown(rearDamper * 0.6, 100), rearMax = StepUp(rearDamper * 2.1, 100)
	})

	------------------------------------------------------------------
	-- Drivetrain - only where there is a differential to adjust
	------------------------------------------------------------------
	--The same lookup drivetrain.ini uses, so the slider and the car cannot disagree.
	local diff = DiffSettingsFor(Sub(Sub(GearboxInfo, "Differential"), "Name"))

	if diff ~= nil and diff.power > 0 then
		SetupEntry(out, "REAR_DIFF_POWER", {
			tab = SETUP_TABS.drivetrain, name = "Diff Power",
			min = StepDown(diff.power * 100 - 30, 5), max = StepUp(diff.power * 100 + 25, 5),
			step = 5, posX = 0.5, posY = 0, help = "HELP_DIFF_POWER"
		})

		SetupEntry(out, "REAR_DIFF_COAST", {
			tab = SETUP_TABS.drivetrain, name = "Diff Coast",
			min = StepDown(diff.coast * 100 - 30, 5), max = StepUp(diff.coast * 100 + 25, 5),
			step = 5, posX = 0.5, posY = 1, help = "HELP_DIFF_COAST"
		})
	end

	--FOUR-WHEEL DRIVE HAS TWO MORE THINGS TO TUNE, AND AC WILL TAKE BOTH.
	--
	--The sliders above move the REAR differential, which on a four-wheel-drive car is one of
	--three - so the two settings that decide how such a car actually behaves, where the torque
	--goes and how hard the axles are tied together, had nothing to move them.
	--
	--These are the only two keys AC accepts for it, spelling and all: AWD_FRONT_TORQUE_DISTRIBUTION
	--and CENTER_DIFF_PRELOAD - the second in American spelling, against the CENTRE_DIFF_PRELOAD
	--that drivetrain.ini needs. Both were read off cars in the library that use them rather than
	--taken from any documentation.
	--
	--Ranges centred on what the car was actually given, the same rule the rest of this file
	--follows, so the slider opens where the car sits rather than pinned at an end.
	local setupTraction, setupCentreName = DriveTypeOf(GearboxInfo, CarCalculator)

	if setupTraction == "AWD" then
		local centre, locked = CentreDiffFor(setupCentreName)

		if centre == nil then
			centre = diff
		end

		local frontShare = FrontShareOf(GearboxInfo, locked)

		SetupEntry(out, "AWD_FRONT_TORQUE_DISTRIBUTION", {
			tab = SETUP_TABS.drivetrain, name = "Front Distribution",
			min = math.max(0, StepDown(frontShare - 20, 5)),
			max = math.min(100, StepUp(frontShare + 20, 5)),
			step = 5, posX = 0.5, posY = 2, help = "HELP_DIFF_POWER"
		})

		SetupEntry(out, "CENTER_DIFF_PRELOAD", {
			tab = SETUP_TABS.drivetrain, name = "Center Preload",
			min = math.max(0, StepDown(centre.preload - 30, 10)),
			max = StepUp(centre.preload + 50, 10),
			step = 10, posX = 0.5, posY = 3, help = "HELP_DIFF_POWER"
		})
	end

	------------------------------------------------------------------
	-- Generic
	------------------------------------------------------------------
	local frontBrakes, rearBrakes = SafeCall(CarCalculator.GetBrakingForces, CarCalculator)

	local frontTorque = NumberOr(Sub(frontBrakes, "BrakingTorque"), 0)
	local rearTorque = NumberOr(Sub(rearBrakes, "BrakingTorque"), 0)
	local totalTorque = frontTorque + rearTorque

	if totalTorque > 0 then
		local bias = frontTorque / totalTorque * 100

		SetupEntry(out, "FRONT_BIAS", {
			tab = SETUP_TABS.generic, name = "Brake Bias",
			min = StepDown(bias - 12, 1), max = StepUp(bias + 12, 1),
			step = 1, posX = 0.5, posY = 0, help = "HELP_BRAKE_BIAS"
		})
	end

	--THE SLIDER HAS TO REACH THE TANK. This read MAX=50 while car.ini took its capacity from the
	--exporter page - so a car with the default 75 litre tank could only ever be filled to 50, and
	--one set to 100 to half. The same token both files, so they cannot disagree again.
	SetupEntry(out, "FUEL", {
		tab = SETUP_TABS.generic, name = "Fuel",
		min = 2, max = "@@GEO:FUEL_MAX|50@@", step = 1, posX = 0.5, posY = 1, help = "HELP_FUEL"
	})

	--AN ELECTRIC CAR HAS NO REV LIMITER TO WIND BACK. The slider is a percentage of the engine's
	--limiter, which on a motor is just its ceiling - there is no valve float to protect and
	--nothing to gain, so offering it says the car has a part it does not.
	if not CarIsElectric(CarCalculator) then
		SetupEntry(out, "ENGINE_LIMITER", {
			showClicks = 1, tab = SETUP_TABS.generic, name = "Engine Limiter",
			min = 95, max = 100, step = 1, posX = 0.5, posY = 2, help = "HELP_REV_LIMITER"
		})
	end

	return JoinLines(out), ratioFiles
end


------------------------------------------------------------------------------------
-- Entry point
------------------------------------------------------------------------------------

function DoExport(CarCalculator, CarFile)
	UAPI.Log("Assetto Corsa export: ")

	local Files = {}
	local Data = {}

	local engineIni, powerLut, drivetrainNote, turboNote, coastNote =
		SafeCall(CACExporter.BuildEngineIni, CarCalculator)

	if type(drivetrainNote) == "string" then
		Data["AC_DrivetrainEfficiency"] = drivetrainNote
	end

	if type(turboNote) == "string" then
		Data["AC_Turbo"] = turboNote
	end

	if type(coastNote) == "string" then
		Data["AC_EngineBraking"] = coastNote
	end

	if type(engineIni) == "string" then
		Files["data/engine.ini"] = engineIni
	end

	if type(powerLut) == "string" then
		Files["data/power.lut"] = powerLut
	end

	local drivetrainIni = SafeCall(CACExporter.BuildDrivetrainIni, CarCalculator)

	if type(drivetrainIni) == "string" then
		Files["data/drivetrain.ini"] = drivetrainIni
	end

	local brakesIni = SafeCall(CACExporter.BuildBrakesIni, CarCalculator)

	if type(brakesIni) == "string" then
		--The DLL fills this in: it needs the disc MESH names, which only the model writer knows.
	--Empty on a car with no disc meshes, which is why the token carries no default text.
	Files["data/brakes.ini"] = brakesIni .. "\n@@GEO:DISCS_GRAPHICS|@@\n"
	end

	local electronicsIni = SafeCall(CACExporter.BuildElectronicsIni, CarCalculator)

	if type(electronicsIni) == "string" then
		Files["data/electronics.ini"] = electronicsIni
		Files["data/abs.lut"] = AbsLut()
		Files["data/traction_control.lut"] = TractionControlLut()
	end

	local carIni = SafeCall(CACExporter.BuildCarIni, CarCalculator)

	if type(carIni) == "string" then
		Files["data/car.ini"] = carIni
	end

	local suspensionsIni = SafeCall(CACExporter.BuildSuspensionsIni, CarCalculator)

	if type(suspensionsIni) == "string" then
		Files["data/suspensions.ini"] = suspensionsIni
	end

	local tyresIni, tyreThermalLut, tyreWearLut, stdThermalData, stdWearData, aiTyresIni =
			SafeCall(CACExporter.BuildTyresIni, CarCalculator)

	if type(tyresIni) == "string" then
		Files["data/tyres.ini"] = tyresIni
	end

	if type(tyreThermalLut) == "string" then
		Files["data/tyres_thermal.lut"] = tyreThermalLut
	end

	if type(tyreWearLut) == "string" then
		Files["data/tyres_wear.lut"] = tyreWearLut
	end

	if type(stdThermalData) == "string" then
		Files["data/tyres_thermal_std.lut"] = stdThermalData
	end

	if type(stdWearData) == "string" then
		Files["data/tyres_wear_std.lut"] = stdWearData
	end

	if type(aiTyresIni) == "string" then
		Files["data/ai_tyres.ini"] = aiTyresIni
	end

	local aeroIni, aeroLut, aeroExtraLuts = SafeCall(CACExporter.BuildAeroIni, CarCalculator)

	if type(aeroIni) == "string" then
		Files["data/aero.ini"] = aeroIni
	end

	--NO drs.ini, ON ANY CAR - because every case that could produce one gave a button that
	--does nothing. Checked 2026-09-16.
	--
	--It used to be written only for a car that HAS active aero but whose aero states came back
	--nil. That happens two ways: the three states differ by under 1 per cent, so the wing barely
	--moves and is written flat on purpose, or the effective-area calls failed. Either way the rear
	--wing (WING_2) is then pointed at aero_unit.lut - a flat 1.0 at every angle - and DRS works by
	--setting `ANGLE=0` on that wing. Looking up angle 0 in a flat table returns the same 1.0 as
	--every other angle, so holding the button changed nothing at all.
	--
	--Making it work in that case would mean inventing how far the wing moves, which is exactly
	--what the flat path is refusing to do: either the car says its wing hardly moves, or it says
	--nothing. And the OTHER case, a car with real states, still must not get one - `MODE=ANGLE`
	--overrides the controllers that already drive its wing from the pedals, and would put it back
	--wrong. Automation's active wing is automatic, so the automatic version is what the car gets.
	--
	--A car exported with an old drs.ini loses it on re-export: data/drs.ini is on the DLL's list
	--of script files swept when the script did not produce them this time.

	--THE PROP FILES, when the car names any part AC can drive.
	--
	--Both are written from the same parse and both are optional: a car with no markers gets
	--neither, and a car whose markers are all functions AC cannot drive gets neither either.
	do
		local markers = SafeCall(PropMarkers, CarCalculator)

		if type(markers) == "table" then
			local gauges = SafeCall(AnalogInstrumentsIni, markers)

			if type(gauges) == "string" then
				Files["data/analog_instruments.ini"] = gauges
			end

			--The speedo's own curve, which is where AC keeps the top of that one dial
			if type(ANALOG_SPEED_CURVE) == "string" then
				Files["data/analog_speed_curve.lut"] = ANALOG_SPEED_CURVE
			end

			--A representative running speed for anything that spins, taken from this car:
			--AC turns these at a fixed rate and cannot tie one to engine revs.
			local spinRpm = NumberOr(Sub(Sub(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"),
				"TrimInfo"), "EngineInfo"), "ModelInfo"), "Results"), "PeakTorqueRPM"), 3000)

			local spins = SafeCall(ExtraAnimationsIni, markers, spinRpm)

			if type(spins) == "string" then
				Files["data/extra_animations.ini"] = spins
			end

			--THE MOVING WING. Its .ksanim is written by the DLL rather than from here, because
			--every keyframe carries the node's whole local transform and only the writer knows
			--it. This ini names that file, so the two must appear together or not at all - a
			--car naming a .ksanim that is not there does not load.
			local wings = SafeCall(WingAnimationsIni, markers)

			if type(wings) == "string" then
				Files["data/wing_animations.ini"] = wings
			end
		end
	end

	--REGEN, on an electric car only. Five small files rather than one because AC's ERS is built
	--that way: the ini names two lookup tables and a controller, and the controller names a
	--third. All of them are written together or none is - a file naming one that is missing is
	--how a car stops loading.
	if SafeCall(CarIsElectric, CarCalculator) == true then
		local ersMotor = SafeCall(CACExporter.ElectricMotor,
			Sub(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "EngineInfo"),
				"ModelInfo"), "Results"))

		local ersIni = SafeCall(CACExporter.BuildElectricErsIni, ersMotor)
		local ersCoast = SafeCall(CACExporter.BuildElectricRegenLut, ersMotor)
		local ersTorque = SafeCall(CACExporter.BuildElectricErsTorqueLut, ersMotor)
		local ersCtrl = SafeCall(CACExporter.BuildElectricErsController)
		local ersGas = SafeCall(CACExporter.BuildElectricErsGasLut)

		if type(ersIni) == "string" and type(ersCoast) == "string"
			and type(ersTorque) == "string" and type(ersCtrl) == "string"
			and type(ersGas) == "string" then
			Files["data/ers.ini"] = ersIni
			Files["data/kers_coast.lut"] = ersCoast
			Files["data/kers_torque.lut"] = ersTorque
			Files["data/ctrl_ers_0.ini"] = ersCtrl
			Files["data/kers_gas.lut"] = ersGas
		end
	end

	--AN ACTIVE WING'S OWN CURVES. Named in aero.ini, so a missing one stops the car loading -
	--they are written from the same call that named them and cannot drift apart.
	if type(aeroExtraLuts) == "table" then
		for name, text in pairs(aeroExtraLuts) do
			if type(text) == "string" then
				Files["data/" .. name] = text
			end
		end
	end

	if type(aeroLut) == "string" then
		Files["data/aero_unit.lut"] = aeroLut
	end

	--Names the model file. AC finds a car's geometry through this and nothing else, so
	--the name here and the one the DLL writes have to agree - both are "model.kn5".
	Files["data/lods.ini"] = JoinLines({
		"; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION,
		"",
		"[COCKPIT_HR]",
		"DISTANCE_SWITCH=6",
		"",
		"[DRIVER_HR]",
		"DISTANCE_SWITCH=25",
		"",
		"[LOD_0]",
		"FILE=model.kn5",
		"IN=0",
		"OUT=10000"
	})

	--colliders.ini is written by the DLL, not from here.
	--
	--The box has to sit on the car's floor, and the floor's height above the road is a
	--number this script cannot get at: it only reaches the plugin through the preview
	--camera's bounding box. Written from here it used SuspensionDetails.RideHeight
	--instead, which reads 0.2005 on the Bweb against a real floor of 0.1004 - so the
	--collision box hung ten centimetres up inside the bodywork, visible in Content
	--Manager. BuildCollidersIni is kept below for its reasoning, but nothing calls it.

	local aiIni = SafeCall(CACExporter.BuildAiIni, CarCalculator)

	if type(aiIni) == "string" then
		Files["data/ai.ini"] = aiIni
	end

	local setupIni, ratioFiles = SafeCall(CACExporter.BuildSetupIni, CarCalculator)

	if type(setupIni) == "string" then
		Files["data/setup.ini"] = setupIni

		--The gear sliders' ratio lists. Named in setup.ini, so written from the same call and
		--only with it - a slider naming a missing .rto is a setup screen that does not open.
		if type(ratioFiles) == "table" then
			for name, text in pairs(ratioFiles) do
				if type(text) == "string" then
					Files["data/" .. name] = text
				end
			end
		end
	end

	--A private channel to the DLL. The model writer lives in C++ and the only car data
	--that ever reaches it is a bounding box, so the wheel sizes and axle positions it
	--needs have to be handed over deliberately. The DLL consumes this and does not write
	--it to disk - AC never sees it.
	--DoExport has no TrimInfo of its own; every other builder fetches its own. Leaving
	--this reading a nil made the whole channel fall back to defaults silently - a 0.31 m
	--wheel and a 0.12 m ride height - which put the collision shell below the floor again.
	local geometryTrim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")

	--The rake sliders, hunted for rather than assumed - see the note where they are emitted.
	local rakeSettings = Sub(geometryTrim, "AestheticSettings")

	if type(rakeSettings) ~= "table" then
		rakeSettings = Sub(Sub(CarCalculator, "CarInfo"), "AestheticSettings")
	end

	if type(rakeSettings) ~= "table" then
		rakeSettings = Sub(Sub(geometryTrim, "SuspensionDetails"), "AestheticSettings")
	end

	local geometryCG = SafeCall(CarCalculator.CalculateDynamicCG, CarCalculator, 0)
	local geometryParams = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
	local geometryTyres = Sub(geometryTrim, "TyreDetails")

	local geometryWheelbase = NumberOr(Sub(geometryParams, "length"), 2.5)
	local geometryLF = NumberOr(Sub(geometryCG, "l_f"), geometryWheelbase * 0.5)

	--Overall height, ground to roof. Read straight off the trim rather than through
	--BodyDimensions: that helper needs width and length as well and returns nil if any one
	--of the three is missing, which is exactly what happened - CAR_HEIGHT arrived as 0 and
	--the DLL's roof anchor never ran at all. A zero still means "never arrived".
	local geometryHeightRaw = Sub(geometryTrim, "Height")

	if not IsNumber(geometryHeightRaw) then
		geometryHeightRaw = Sub(Sub(geometryTrim, "Body"), "Height")
	end

	local geometryHeight = NumberOr(geometryHeightRaw, 0) * 0.01

	--BOTH ANSWERS FROM ONE CALL, and read into locals rather than picked out inline.
	--
	--This read `select(2, SteeringMeshIndex(...))` and **`select` does not exist in Automation's
	--Lua sandbox** - the whole export died with "attempt to call global 'select' (a nil value)".
	--A plain multiple assignment is core language and needs no library at all, which is the
	--safer shape here whatever the sandbox happens to allow: see the note on `math` beside
	--SquareRoot for the same lesson.
	local steerMesh, steerSign, steerAxis = SteeringMeshIndex(CarCalculator)

	local geometryLines = {
		"[GEOMETRY]",
		--THE DLL CANNOT READ THE DESCRIPTION. `!ev!` is only visible to this script, and the
		--flames, which the DLL writes from the exhaust geometry, are the one thing that has to
		--know. This is the channel that already exists for exactly this - it is consumed by the
		--DLL and never written out.
		string.format("ELECTRIC=%d", CarIsElectric(CarCalculator) and 1 or 0),
		--WHICH MESH IS THE STEERING WHEEL, as an instance index the DLL can match against a
		--fixture mesh name. -1 for a car that does not declare one. Only this side can read the
		--description, and only the DLL knows mesh names, so the answer has to cross here.
		string.format("STEER_MESH=%d", steerMesh or -1),
		--Which way it turns: -1 when the marker's rotation axis is negative. The car this was
		--built for really does steer backwards in Automation and in BeamNG, so AC matching it
		--is correct rather than a bug to paper over.
		string.format("STEER_SIGN=%d", steerSign or 1),
		--Which of the steering fixture's own axes the wheel turns about.
		string.format("STEER_AXIS=%d", steerAxis or 3),
		string.format("WHEEL_RADIUS_FRONT=%.5f",
			NumberOr(Sub(Sub(geometryTyres, "Front"), "OverallDiameter"), 620) * 0.0005),
		string.format("WHEEL_RADIUS_REAR=%.5f",
			NumberOr(Sub(Sub(geometryTyres, "Rear"), "OverallDiameter"), 620) * 0.0005),
		string.format("TYRE_WIDTH_FRONT=%.5f",
			NumberOr(Sub(Sub(geometryTyres, "Front"), "Width"), 205) * 0.001),
		string.format("TYRE_WIDTH_REAR=%.5f",
			NumberOr(Sub(Sub(geometryTyres, "Rear"), "Width"), 205) * 0.001),
		string.format("TRACK_FRONT=%.5f", NumberOr(Sub(geometryParams, "FrontTrackWidth"), 1.4)),
		string.format("TRACK_REAR=%.5f", NumberOr(Sub(geometryParams, "RearTrackWidth"), 1.4)),
		--Not a placement - a check on one. See WheelPlaneExpected.
		string.format("PLANE_EXPECT_FRONT=%.5f",
			CACExporter.WheelPlaneExpected(CarCalculator, rakeSettings, "Front")),
		string.format("PLANE_EXPECT_REAR=%.5f",
			CACExporter.WheelPlaneExpected(CarCalculator, rakeSettings, "Rear")),
		string.format("AXLE_FRONT=%.5f", geometryLF),
		string.format("AXLE_REAR=%.5f", -NumberOr(Sub(geometryCG, "l_r"), geometryWheelbase - geometryLF)),
		string.format("CG_HEIGHT=%.5f", CentreOfGravityHeight(CarCalculator)),
		string.format("WHEELBASE=%.5f", geometryWheelbase),
		--The car's overall height, ground to roof. The DLL uses it to find the ground in
		--Automation's model space: the roof is the same physical point in both frames, so
		--ground = bodyMaxY - height. Nothing else exported gives it that anchor.
		string.format("CAR_HEIGHT=%.5f", geometryHeight),
		string.format("RIDE_HEIGHT=%.5f",
			NumberOr(Sub(Sub(geometryTrim, "SuspensionDetails"), "RideHeight"), 12) * 0.01),
		--THE RAKE, WHICH REACHES THE EXPORT NOWHERE ELSE.
		--
		--Automation's wheel matrices come over LEVEL - measured at 0.380493 and 0.379087 on
		--a truck that is visibly nose-down - and the body mesh is level too, so nothing in
		--the geometry carries the car's attitude. The only record of it is a pair of editor
		--sliders, FrontRideHeight and RearRideHeight, which sit in AestheticSettings beside
		--FrontTyreSize and Rear_Wheel_Offset. Of eleven cars here, eight have them equal and
		--one reads front 8 rear 16.
		--
		--The SAVE FILE and the RUNTIME API do not agree on shape - the file stores
		--FrontSpringStiffness flat where the API nests it under SuspensionDetails.Front - so
		--the table is looked for in both plausible places. -999 means it was not found at
		--all, which is a different answer from "found, and level", and the report says which.
		string.format("RAKE_FRONT=%.5f", NumberOr(Sub(rakeSettings, "FrontRideHeight"), -999)),
		string.format("RAKE_REAR=%.5f", NumberOr(Sub(rakeSettings, "RearRideHeight"), -999)),
		--The slider rake in METRES, already scaled. The DLL turns the body by this plus the
		--tyre difference; suspensions.ini gets this alone, because AC makes the tyre part
		--itself. One definition, so the mesh and the physics cannot drift apart.
		string.format("RAKE_OFFSET=%.5f", RakeSliderHeight(CarCalculator))
	}

	--THE TANK IS TYPED IN REAL LITRES AND AC COUNTS ITS OWN, so the conversion travels with the
	--rest of the geometry: only the DLL knows the typed capacity, and only this side knows what
	--the car is burning. See FuelProperties.
	--
	--NOT ON AN ELECTRIC CAR. Its store is never drained, so its litres are pure ballast standing
	--in for the battery, and Automation still names whatever fuel the donor engine ran - the GT3
	--EV reports an E70 blend. Scaling that would move the car's mass for a reason that does not
	--apply to it.
	if not CarIsElectric(CarCalculator) then
		local fuelInfo = FuelProperties(CarCalculator)

		geometryLines[#geometryLines + 1] =
			string.format("FUEL_VOLUME_SCALE=%.5f", fuelInfo.volumeScale)
	end

	--EVERY PROP THE CAR NAMES, as instance indices the DLL can match against fixture mesh
	--names. One key per kind, because the channel carries numbers and nothing else - the
	--DLL turns each into a node name of its own so AC has something to point at.
	--
	--Only the kinds AC can actually drive are sent. A marker for a function with no AC
	--equivalent is parsed and then left alone rather than given a node nothing will turn.
	do
		local markers = PropMarkers(CarCalculator)

		for i = 1, #markers do
			local marker = markers[i]

			if marker.mesh ~= nil then
				local gauge = PropGaugeFor(marker.name)

				--WHICH OF THE FIXTURE'S OWN AXES IT TURNS ABOUT, alongside which mesh it is.
				--The marker states the axis in the FIXTURE's space, and only the DLL knows
				--which way that points once the vertices are in body space.
				local key = nil

				if gauge ~= nil then
					key = gauge.key
				elseif marker.slot ~= nil then
					key = marker.slot
				end

				--The other side of a mirrored spinner: same fixture, same axis, and a flag
				--saying the DLL wants the reflected mesh rather than the one it matched.
				if marker.mirrorSlot ~= nil then
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s=%d", marker.mirrorSlot, marker.mesh)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_AXIS=%d", marker.mirrorSlot, marker.axis)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_MIRROR=1", marker.mirrorSlot)

					--The same rotation as its twin; the writer's thinness test sorts out which way the
					--reflection turns it
					if marker.pivot ~= nil then
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_RX=%.5f", marker.mirrorSlot, marker.pivot.rx)
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_RY=%.5f", marker.mirrorSlot, marker.pivot.ry)
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_RZ=%.5f", marker.mirrorSlot, marker.pivot.rz)
					end
				end

				if key ~= nil then
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s=%d", key, marker.mesh)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_AXIS=%d", key, marker.axis)

					--HOW FAR IT TRAVELS, for a part that holds a position rather than spinning.
					--Sent only for those: the DLL writes an animation when it sees a non-zero
					--swing, so sending one for a spinner would produce a keyframed file for a
					--part that is already turning by another mechanism.
					--HOW FAR THE LEVER MOVES IT, in degrees at full travel. Its own key rather
					--than the swing above: a non-zero swing is what tells the writer to produce
					--a .ksanim, and these are turned by a script instead.
					if PROP_HANDBRAKE[marker.name] ~= nil then
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_TURN=%.4f", key, marker.swing * marker.sign)

						--IN METRES. BeamNG's own props translate in metres, and the size settles
						--it either way: the bus's doors carry 0.2, which is 20 cm of plug travel
						--read as metres and two millimetres read as centimetres - and two
						--millimetres is not something a tester would notice, let alone report.
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_SLIDE=%.4f", key, marker.slide or 0)
					end

					if marker.name == "wing" then
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_SWING=%.4f", key, marker.swing * marker.sign)

						--AND WHERE ALONG IT THE PART RESTS. AC plays the animation from the
						--wing's angle across the MIN..MAX that wing_animations.ini states, and
						--the resting angle sits INSIDE that range rather than at its start -
						--zero between -10 and +20, so a third of the way along. Computed from
						--the same two constants the ini is written from, so the animation and
						--the file that plays it cannot disagree about which frame is rest.
						geometryLines[#geometryLines + 1] = string.format(
							"PROP_%s_REST=%.6f", key, ActiveAeroRestFraction())
					end
				end

				--AND WHERE IT PIVOTS, straight from Automation rather than worked out from the
				--shape. The DLL had been using the mesh matrix's translation, which is the
				--middle of the template and not the mount, so every needle turned about the
				--middle of its own blade. See PropFixturePivot.
				--
				--Sent for the steering wheel too, under its own key, because that one is not a
				--gauge and does not go through the table above.
				if marker.pivot ~= nil and key ~= nil then
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_PX=%.5f", key, marker.pivot.x)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_PY=%.5f", key, marker.pivot.y)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_PZ=%.5f", key, marker.pivot.z)
					--AND HOW THE FIXTURE IS TURNED, so a needle on an angled dial can turn about
					--that dial's face rather than the car's straight axis. See the writer.
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_RX=%.5f", key, marker.pivot.rx)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_RY=%.5f", key, marker.pivot.ry)
					geometryLines[#geometryLines + 1] =
						string.format("PROP_%s_RZ=%.5f", key, marker.pivot.rz)
				end

				if marker.pivot ~= nil and marker.name == "steering" then
					geometryLines[#geometryLines + 1] =
						string.format("STEER_PX=%.5f", marker.pivot.x)
					geometryLines[#geometryLines + 1] =
						string.format("STEER_PY=%.5f", marker.pivot.y)
					geometryLines[#geometryLines + 1] =
						string.format("STEER_PZ=%.5f", marker.pivot.z)
					--The column's rake, in degrees. See PropFixturePivot.
					geometryLines[#geometryLines + 1] =
						string.format("STEER_RAKE=%.5f", marker.pivot.rx)
				end
			end
		end
	end

	--EVERY PAINT'S FLAKE, keyed by the colour its materials will arrive wearing - see PaintFlakes.
	--The DLL carries no notion of a paint, so the tint is the join between the two sides.
	do
		local flakes = SafeCall(PaintFlakes, CarCalculator)

		if type(flakes) == "table" and pairs ~= nil then
			SafeCall(function()
				for hex, amount in pairs(flakes) do
					geometryLines[#geometryLines + 1] =
						string.format("PAINT_FLAKE_%s=%.4f", hex, amount)
				end

				return true
			end)
		end
	end

	--AND HOW SHINY EACH ONE IS - see PaintShine. Same join, same shape.
	do
		local shine, rough = SafeCall(PaintShine, CarCalculator)

		if type(shine) == "table" and pairs ~= nil then
			SafeCall(function()
				for hex, amount in pairs(shine) do
					geometryLines[#geometryLines + 1] =
						string.format("PAINT_SHINE_%s=%.4f", hex, amount)
				end

				for hex, amount in pairs(type(rough) == "table" and rough or {}) do
					geometryLines[#geometryLines + 1] =
						string.format("PAINT_ROUGH_%s=%.4f", hex, amount)
				end

				return true
			end)
		end
	end

	--FIXTURES THE CAR PAINTED `AC_MIRROR`, as list positions. Same convention as a `~prop:`
	--marker: the DLL turns a position into a mesh through the alignment it already builds.
	do
		local mirrors = SafeCall(MirrorFixturePositions, CarCalculator)

		if type(mirrors) == "table" then
			for i = 1, #mirrors do
				geometryLines[#geometryLines + 1] =
					string.format("MIRROR_FIXTURE_%d=%d", i - 1, mirrors[i])
			end
		end
	end

	--FIXTURES PLACED FREELY IN 3D, which the body's stamp must never cut. Same channel and the
	--same list positions as the mirrors - see FreeFixturePositions.
	do
		local free = SafeCall(FreeFixturePositions, CarCalculator)

		if type(free) == "table" then
			for i = 1, #free do
				geometryLines[#geometryLines + 1] =
					string.format("FREE_FIXTURE_%d=%d", i - 1, free[i])
			end
		end
	end

	--FIXTURES THE CAR PAINTED `AC_INFO`, for CSP's Android Auto head unit. Same channel and the
	--same list positions as the mirrors; the DLL picks the screen within the fixture.
	do
		local screens = SafeCall(PaintedFixturePositions, CarCalculator, "AC_INFO")

		if type(screens) == "table" then
			for i = 1, #screens do
				geometryLines[#geometryLines + 1] =
					string.format("INFO_FIXTURE_%d=%d", i - 1, screens[i])
			end
		end
	end

	Files["__exporter_geometry.ini"] = JoinLines(geometryLines)

	--The fixture types in order, so the DLL can align its own mesh list against them. Private
	--like the geometry channel - consumed there, never written out beside the car.
	do
		local types = SafeCall(FixtureTypeList, CarCalculator)

		if type(types) == "string" then
			Files["__exporter_fixtures.ini"] = types
		end
	end

	--Graphics configuration. Every one of these exists in all 101 stock cars and in the
	--hand-built one that works, and the exporter wrote none of them - which matters more
	--than it first looked, because AC has been crashing inside its renderer. In
	--particular driver3d.ini is how AC knows which driver model to load at all.
	--Same derivation as car.ini uses; eyeSide/eyeHeight there are locals of that function,
	--so they have to be recomputed rather than referenced.
	local dashWidth, dashBodyHeight = BodyDimensions(CarCalculator)

	local eyeHeight = 0.95
	local eyeSide = 0.32

	if IsNumber(dashBodyHeight) then
		eyeHeight = dashBodyHeight * 0.80
	end

	if IsNumber(dashWidth) then
		eyeSide = dashWidth * 0.20
	end

	--data/fuel_cons.ini - what AC uses to estimate how much fuel a race needs.
	--
	--Automation reports Results.Economy in litres per 100 km, so the arithmetic is just its
	--reciprocal - but its figure is a ROAD CYCLE and AC's is a car being raced, which are not
	--the same number. Converted straight through, a GT3 came out at 6.1 km per litre against
	--a stock fleet running 1.61 to 2.21 with a median of 1.95. Three times too economical is
	--not a rounding error: this field is what tells a player how much fuel to put in, and
	--being wrong the optimistic way strands the car.
	--
	--So the road figure is divided by a track-pace factor chosen to land a normal car in the
	--fleet's own range, which is the same calibration used everywhere else here. It is one
	--constant and it is an estimate for a UI, not physics - AC burns fuel from the engine's
	--own output, not from this.
	do
		local economy = NumberOr(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
			"Results"), "Economy"), 0)
		local perLitre = FuelKmPerLitre(CarCalculator)

		if perLitre > 0 then
			--IN THE SAME LITRES THE TANK IS WRITTEN IN. This tells AC how much to load for a
			--race, and the tank it loads into is counted in AC's litres of 0.75 kg - so a fuel
			--denser than that goes further per AC litre than per real one. Electric cars keep
			--the plain figure, since their store is not converted either.
			local fuelInfo = FuelProperties(CarCalculator)
			local scale = CarIsElectric(CarCalculator) and 1 or fuelInfo.volumeScale
			local perAcLitre = perLitre / scale

			Files["data/fuel_cons.ini"] = JoinLines({
				"; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION,
				string.format("; Automation's economy is %.2f l/100km on its own cycle, which is",
					economy),
				string.format("; %.2f km per litre - divided by %.1f for racing pace.",
					100.0 / economy, TRACK_PACE_FACTOR),
				string.format("; %s at %.3f kg/l, so %.4f km per AC litre of 0.75 kg.",
					fuelInfo.name, fuelInfo.density, perAcLitre),
				"",
				"[FUEL_EVAL]",
				string.format("KM_PER_LITER=%.4f", perAcLitre)
			})
		end
	end

	Files["data/driver3d.ini"] = JoinLines({
		"; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION,
		"; The stock AC driver, sitting at the origin. Automation models no occupant.",
		"",
		"[MODEL]",
		"NAME=driver",
		"POSITION=0,0,0",
		"",
		"[STEER_ANIMATION]",
		"NAME=steer.ksanim",
		"LOCK=200",
		"",
		"[SHIFT_ANIMATION]",
		"BLEND_TIME=100",
		"POSITIVE_TIME=150",
		"STATIC_TIME=10",
		"NEGATIVE_TIME=150",
		"PRELOAD_RPM=6000",
		"INVERT_SHIFTING_HANDS=0",
		"",
		--WITHOUT THESE YOU SEE THROUGH THE DRIVER'S HEAD. The stock driver model carries
		--both a helmet mesh and the face geometry underneath it, and the two intersect -
		--Kunos hide both and draw the head from the skin instead. Leave them out and bits
		--of face poke through the helmet, which is exactly what Content Manager reports as
		--"incorrect driver params". This pair is what 20 of the 28 installed cars using
		--this driver model write, the modern Kunos GT3 cars among them.
		"[HIDE_OBJECT_0]",
		"NAME=DRIVER:HELMET",
		"",
		"[HIDE_OBJECT_1]",
		"NAME=DRIVER:GEO_Driver_FACE",
		"",
		"[HEAD_MOVEMENT]",
		"FILTER=0.15",
		"MAX_G=2.0",
		"ROLL_MAX_DEG=-12.0",
		"PITCH_MAX_DEG=-15",
		"YAW_MAX_DEG=20"
	})

	--THE SAME EYE car.ini uses - Automation's own driver camera, through the DLL - with the
	--bounding-box guess only as the fallback, exactly as DRIVEREYES has it. Measured across 123
	--library cars, a dash camera sits AT the eye sideways and in height and 0.15 m ahead of it;
	--see DASH_CAM_Z. This used to write the guess outright, which disagreed with Automation's
	--camera by 8 cm sideways and 18 cm in height on the test car. The Z fallback is car.ini's
	--own, -0.10, plus that 0.15.
	Files["data/dash_cam.ini"] = JoinLines({
		"[DASH_CAM]",
		string.format("POS=@@GEO:EYE_X|%.4f@@,@@GEO:EYE_Y|%.4f@@,@@GEO:DASH_CAM_Z|0.05@@",
			eyeSide, eyeHeight),
		"EXP=27"
	})

	--Names the model's own nodes, which is why this one has to agree with the kn5
	Files["data/proview_nodes.ini"] = JoinLines({
		"[NODES]",
		"BODY=0",
		"WHEEL_LF=0",
		"WHEEL_RF=0",
		"WHEEL_LR=0",
		"WHEEL_RR=0",
		"SUSP_LF=0",
		"SUSP_RF=0",
		"SUSP_LR=0",
		"SUSP_RR=0"
	})

	--cameras.ini is deliberately NOT written. It defines hand-placed cockpit camera
	--positions, and there is nothing in Automation to place them from - a single invented
	--seat position inside a featureless box is worse than nothing, and AC falls back to
	--sensible defaults when the file is absent. Adding one broke camera behaviour in
	--testing; removing it restored the previous, working behaviour.

	--A skin is not optional. Without one AC has nothing to show in the car list and parts
	--of the menus break outright, so an empty folder is not enough - it needs this file,
	--plus the preview and livery images the DLL writes beside it.
	Files["skins/default/ui_skin.json"] = JoinLines({
		"{",
		"  \"skinname\": \"Default\",",
		"  \"drivername\": \"\",",
		"  \"country\": \"\",",
		"  \"team\": \"\",",
		"  \"number\": \"0\",",
		"  \"priority\": 1",
		"}"
	})

	local uiCarJson = SafeCall(CACExporter.BuildUiCarJson, CarCalculator)

	if type(uiCarJson) == "string" then
		Files["ui/ui_car.json"] = uiCarJson
	end

	-- Keep the source car alongside the output so an export can always be traced back
	local platformName = tostring(Sub(Sub(Sub(CarCalculator, "CarInfo"), "PlatformInfo"), "Name"))
	local trimName = tostring(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Name"))

	Files[platformName .. " - " .. trimName .. ".car"] = CarFile


	-- A dump of what Automation actually hands the Lua, written beside the car.
	--
	-- The C++ SDK has no description field anywhere - AuCarExpCarData carries only the car
	-- name, height offset, body shape and the plugin's own settings - so if the car's
	-- description text reaches an exporter at all, it reaches it here. Rather than guess at
	-- field names, this walks the tables and records what is really in them.
	local dumpLines = {}
	local dumpCount = 0

	--PER SECTION, NOT PER FILE. A single shared budget lets one section starve another, and
	--it did: CarInfo alone spent 1019 of a 1200 line cap, PlatformInfo spent the remainder on
	--material property lists, and ModelInfo - which holds compression, cam profile, the
	--mufflers and the noise figures - came out completely EMPTY. The section header printed
	--with nothing under it, which reads like an absent table rather than an exhausted budget.
	--
	--So the counter resets per section below and this is each section's own allowance. The
	--file gets longer; every section gets seen.
	--HIGH ENOUGH NOT TO TRUNCATE, which 800 was not: CarInfo and ModelInfo both stopped
	--dead ON that number, so every dump was an arbitrary 800-entry slice of each. Lua's
	--`pairs` has no defined order, so WHICH 800 varied between cars and between runs - a
	--field would appear on one car and be missing on the next with nothing actually
	--different about them.
	--
	--That is worse than a small file. It was read as evidence: AspirationType looked absent
	--on every boosted engine and present on naturally aspirated ones, which led to a whole
	--theory about how Automation models aspiration. It was simply cut off. The dump is a
	--diagnostic text file measured in hundreds of kilobytes; being complete matters far more
	--than being small.
	local DUMP_LIMIT = 20000

	local function DumpValue(path, value, depth)
		if dumpCount > DUMP_LIMIT then
			return
		end

		local kind = type(value)

		if kind == "string" then
			local text = value

			if string ~= nil and string.len ~= nil and string.sub ~= nil then
				if string.len(text) > 160 then
					text = string.sub(text, 1, 160) .. "..."
				end
			end

			dumpCount = dumpCount + 1
			dumpLines[#dumpLines + 1] = path .. "  [string] " .. text
		elseif kind == "number" or kind == "boolean" then
			dumpCount = dumpCount + 1
			dumpLines[#dumpLines + 1] = path .. "  [" .. kind .. "] " .. tostring(value)
		elseif kind == "table" and depth > 0 then
			if pairs == nil then
				dumpLines[#dumpLines + 1] = path .. "  [table] - pairs unavailable"
				return
			end

			local ok = SafeCall(function()
				for k, v in pairs(value) do
					DumpValue(path .. "." .. tostring(k), v, depth - 1)
				end
				return true
			end)

			if ok == nil then
				dumpLines[#dumpLines + 1] = path .. "  [table] - could not enumerate"
			end
		elseif kind == "table" then
			dumpCount = dumpCount + 1
			dumpLines[#dumpLines + 1] = path .. "  [table]"
		end
	end

	local roots = { "CarInfo", "ModelInfo", "TrimInfo", "Results", "TrimResults", "Body" }

	for i = 1, #roots do
		local root = Sub(CarCalculator, roots[i])

		if root ~= nil then
			dumpLines[#dumpLines + 1] = "==== CarCalculator." .. roots[i] .. " ===="
			dumpCount = 0
			DumpValue(roots[i], root, 3)
			dumpLines[#dumpLines + 1] = ""
		else
			dumpLines[#dumpLines + 1] = "==== CarCalculator." .. roots[i] .. " : absent ===="
			dumpLines[#dumpLines + 1] = ""
		end
	end

	--THE ENGINE TABLES, WHICH THE ROOTS ABOVE CANNOT REACH.
	--
	--EngineInfo sits at CarInfo.TrimInfo.EngineInfo, and walking from CarInfo at depth 3
	--spends the whole budget getting there - CarInfo, TrimInfo, EngineInfo - so it was only
	--ever printed as "[table]" with nothing inside. That single blind spot is why the
	--cylinder count was hunted for by name-matching, and why a previous session concluded an
	--entire SDK mechanism was missing to reach values that were plainly readable all along.
	--
	--So they get their own sections with a fresh depth each. Between them they carry bore,
	--stroke, compression, cam profile, VVT/VVL, the valve counts, the intake and exhaust
	--parts, the mufflers, and the noise figures.
	local engineRoots = {
		{ "CarInfo.TrimInfo.EngineInfo.PlatformInfo",
			Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "EngineInfo"),
				"PlatformInfo") },
		{ "CarInfo.TrimInfo.EngineInfo.ModelInfo",
			Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "EngineInfo"),
				"ModelInfo") },
		--Its own root because it sits one level too deep for the section above: the dump
		--printed "Results.WeightBreakdown.BaseValues  [table]" and stopped, and the flywheel
		--weight the sound needs is inside it. A targeted root is cheaper than raising the
		--depth for everything, which would spend the whole section budget on part costs.
		{ "CarInfo.TrimInfo.EngineInfo.ModelInfo.Results.WeightBreakdown",
			Sub(Sub(Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "EngineInfo"),
				"ModelInfo"), "Results"), "WeightBreakdown") }
	}

	for i = 1, #engineRoots do
		local label, root = engineRoots[i][1], engineRoots[i][2]

		dumpLines[#dumpLines + 1] = "==== " .. label .. " ===="

		if root ~= nil then
			dumpCount = 0
			DumpValue(label, root, 3)
		else
			dumpLines[#dumpLines + 1] = label .. " : absent"
		end

		dumpLines[#dumpLines + 1] = ""
	end

	--EVERY FIXTURE, FIELD BY FIELD.
	--
	--The dump above stops three levels down, and a fixture's own fields sit below that - so
	--the list Automation actually keys its lights off has never been visible here.
	--
	--WHY THIS IS WORTH LOOKING AT. The C++ side asks each MATERIAL for its light type, and on
	--one car that answer is junk: FixtureBulb_Light_001, a generic uncoloured bulb, comes back
	--as HeadLight on four fixtures and BrakeLight on five more, same material name, same tint,
	--same unset light colour. Following it puts headlights on the brake pedal.
	--
	--The BeamNG exporter reads TrimInfo.Fixtures from Lua instead - it walks the list and
	--indexes fields by number - and it gets these cars right. So the assignment a builder
	--actually makes may live on the FIXTURE rather than on the material, in which case the
	--material light type is the wrong question and always was.
	--
	--Printed by index because the field names are not exposed; matching them up against what
	--the car shows in Automation is the point of the exercise.
	do
		local fixtures = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Fixtures")

		dumpLines[#dumpLines + 1] = ""
		dumpLines[#dumpLines + 1] = "==== TrimInfo.Fixtures ===="

		if type(fixtures) ~= "table" then
			dumpLines[#dumpLines + 1] = "  not a table: " .. type(fixtures)
		else
			dumpLines[#dumpLines + 1] = string.format("  %d fixtures", #fixtures)

			for i = 1, #fixtures do
				local fixture = fixtures[i]

				if type(fixture) == "table" then
					local parts = {}

					for k = 1, 40 do
						local v = fixture[k]

						if type(v) == "table" then
							--TABLES ARE THE POINT, and the first version skipped them. A
							--fixture's LIGHT SLOTS are per-slot data, so if the assignment a
							--builder makes lives anywhere on the fixture it lives in a nested
							--table - which is exactly what was being filtered out.
							local inner = {}

							for j = 1, 20 do
								local slot = v[j]

								if slot ~= nil and type(slot) ~= "table"
									and type(slot) ~= "function" then
									inner[#inner + 1] = string.format("%d:%s", j,
										tostring(slot))
								end
							end

							--SORTED, because the ORDER is now the question being asked.
							--
							--These are string-keyed Lua tables, so pairs() hands them back in
							--hash order - and two dumps of the same car can differ. The slot
							--names carry their own index (opaqueglass_1, opaqueglass_2), so
							--sorting by name puts them in the fixture's own numbering, which
							--is what the index-buffer order in the geometry report has to be
							--compared against. Unsorted, the comparison is meaningless.
							local keys = {}

							for ik, iv in pairs(v) do
								if type(ik) == "string" and type(iv) ~= "table"
									and type(iv) ~= "function" then
									keys[#keys + 1] = ik
								end
							end

							table.sort(keys)

							for ki = 1, #keys do
								inner[#inner + 1] = string.format("%s:%s", keys[ki],
									tostring(v[keys[ki]]))
							end

							parts[#parts + 1] = string.format("[%d]={%s}", k,
								table.concat(inner, ","))
						elseif v ~= nil and type(v) ~= "function" then
							parts[#parts + 1] = string.format("[%d]=%s", k, tostring(v))
						end
					end

					dumpLines[#dumpLines + 1] = string.format("  fixture %d: %s",
						i - 1, table.concat(parts, "  "))
				end
			end
		end
	end

	-- The top level too, one deep, in case a description hangs off CarCalculator itself
	dumpLines[#dumpLines + 1] = "==== CarCalculator (one level) ===="
	DumpValue("CarCalculator", CarCalculator, 1)

	--THE PAINTS, DEEPER THAN THE REST, because a paint's NAME is how a car can mark a mirror.
	--
	--A material's name never reaches the DLL as anything the user chose: materials arrive as
	--Automation's own `M_Carpaint`, `MI_Metal_Chrome_02_Medium` and so on, with paints flagged
	--by `IsPaint()` rather than named. But `PaintParameters.Paints` is keyed by GUID and the
	--user's chosen name sits inside, and fixture field 15 maps each PANEL of a fixture to the
	--GUID painted on it - so a paint called `AC_MIRROR` can be found and traced to the exact
	--panels wearing it, with no Automation-side mod at all.
	--
	--Read off the save file so far, not the API, which stops at `[table]` four levels down.
	--This is here to confirm the API carries the same shape before anything is built on it.
	do
		local paints = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "PaintParameters")

		if paints ~= nil then
			dumpLines[#dumpLines + 1] = ""
			dumpLines[#dumpLines + 1] = "==== TrimInfo.PaintParameters (deep) ===="
			dumpCount = 0
			--SIX, BECAUSE FOUR STOPPED ONE STEP SHORT OF THE ONLY NUMBERS THAT MATTER.
			--
			--A paint's colour lives at PaintParameters > Paints > guid > 2 > CarBaseColor, which
			--is five deep, so four printed "[table]" and stopped. Reported 2026-09-17: a car whose
			--"LavaMetallic" body came out bright orange in AC against the dark orange Automation
			--renders - and the material tint the exporter reads, FF3F00, is exactly the bright
			--one. The paint's own base colour and its MasterFlake sit one level below where this
			--was looking, so neither could ever be read.
			--SEVEN NOW, for the same reason it went to six: `Base Shininess` and
			--`editable_Roughness` sit one level deeper again, and at six they printed as
			--"[table]" with the number inside unread. PaintShine reads them; this is how
			--their scale gets checked against what the car actually looks like.
			DumpValue("PaintParameters", paints, 7)
		end
	end

	--THE CENTRE OF MASS, DEEPER THAN THE REST, because the ride height turns on it.
	--
	--`hCG` comes from `CalculateDynamicCG(0).h_cg` and everything about where the car sits is
	--built on it: `GRAPHICS_OFFSET` is -hCG and `BASEY` is radius - hCG, so a car whose hCG is
	--overstated has its body drawn too far above its own wheels and reads as sitting high.
	--
	--Measured across seven exported cars, five need lowering by 5 to 7 percent of their hCG and
	--two need nothing at all - which is what an hCG that is sometimes wrong would look like, and
	--not what any suspension quantity would. `CachedCG` is Automation's own answer to the same
	--question, with the mass vectors it was built from, so the two can be compared instead of
	--argued about. It stops at `[table]` in the main dump because it sits four levels down.
	do
		local cg = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "CachedCG")

		if cg ~= nil then
			dumpLines[#dumpLines + 1] = ""
			dumpLines[#dumpLines + 1] = "==== TrimInfo.CachedCG (deep) ===="
			dumpCount = 0
			DumpValue("CachedCG", cg, 4)
		end
	end

	--WHAT DRIVES THE WHEELS, as both places Automation keeps it. Gearbox.DriveType sits four
	--levels down and printed "[table]" on every car, which is how a locked 4x4 shipped as rear
	--drive twice: the fallback read DriveType.Name, which nobody had ever seen. See DriveTypeOf.
	do
		local gearbox = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Gearbox")
		local params = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

		dumpLines[#dumpLines + 1] = ""
		dumpLines[#dumpLines + 1] = "==== Gearbox.DriveType (deep) and the car parameters' drive fields ===="
		dumpCount = 0
		DumpValue("DriveType", Sub(gearbox, "DriveType"), 3)
		DumpValue("GetCarParameters.DrivenWheels", Sub(params, "DrivenWheels"), 1)
		DumpValue("GetCarParameters.CenterDiff", Sub(params, "CenterDiff"), 1)

		local traction, centre = DriveTypeOf(gearbox, CarCalculator)
		dumpLines[#dumpLines + 1] = "DriveTypeOf -> " .. tostring(traction) .. ", centre " .. tostring(centre)
	end

	--THE SUSPENSION TABLES, DEEP, TO SETTLE WHAT THE ANTI-ROLL BAR FIGURE MEANS.
	--
	--`SuspensionDetails.*.ARBStiffness` is written straight into AC's `[ARB]`, and that is a
	--UNIT MISMATCH. Camshaft's own BeamNG exporter says what the number is: the twist rate of
	--the BAR, in Nm/rad, with Automation always using a 0.15 m arm. AC's `[ARB]` wants the
	--bar's contribution to ROLL stiffness, which is a different quantity entirely - hence bars
	--that carry 2% of our cars' roll stiffness against 25% across 118 readable AC cars.
	--
	--Converting it as a textbook U-bar (K = 4*C*b^2/a^2) over-shoots just as badly in the other
	--direction: 47x to 185x bigger, up to 444000 Nm/rad where the whole AC fleet sits under
	--24200, and a fleet roll gradient of 0.66 deg/g, stiffer than an F1 car. So the 0.15 m arm
	--is not a real lever arm and the figure is not a literal bar spec either.
	--
	--WHAT WOULD SETTLE IT is Automation publishing a roll quantity of its own - a roll
	--stiffness, a roll gradient, a roll angle at some lateral g. That is exactly how the spring
	--rate was settled: `CachedSuspension.CaseA` turned out to carry three identities that named
	--the units beyond argument, and no fitting was needed once they were read. Both tables stop
	--at `[table]` in the main dump, so nobody has ever seen inside them.
	do
		local trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
		local details = Sub(trim, "SuspensionDetails")
		local cached = Sub(trim, "CachedSuspension")

		if details ~= nil or cached ~= nil then
			dumpLines[#dumpLines + 1] = ""
			dumpLines[#dumpLines + 1] = "==== SUSPENSION TABLES (deep) - see the ARB unit question ===="
			dumpCount = 0

			if details ~= nil then
				DumpValue("SuspensionDetails", details, 4)
			end

			if cached ~= nil then
				DumpValue("CachedSuspension", cached, 4)
			end

			local sway = Sub(trim, "SwayBars")

			if sway ~= nil then
				DumpValue("SwayBars", sway, 3)
			end
		end
	end

	--FIXTURES, DEEPER THAN THE REST, and only a few of them.
	--
	--WHY THIS IS HERE. Functional props - a steering wheel that turns, a needle that sweeps -
	--are described in two places and neither can be read yet. Automation's BeamNG exporter takes
	--them from `~prop:<id>,<function>,...~` markers in the description, and ALSO from
	--`TrimInfo.Fixtures[i][30]`, an ExportDetails table carrying the same fields without any text
	--parsing. The dump stops at `Fixtures.N  [table]` because it runs three levels from CarInfo,
	--so which of those exists here is unknown.
	--
	--AND THE ID DOES NOT MEAN WHAT IT LOOKS LIKE. A marker reading `~prop:73,steering,...~` was
	--checked against the car's own model: mesh `..._73_0` is a NUMBER PLATE on the rear bumper.
	--Another car's `~prop:82,...~` has no mesh numbered 82 at all. So the number in a fixture
	--MESH NAME and the number in a prop marker are different schemes, and mapping one to the
	--other needs whatever a fixture actually carries - a name, a position, something.
	--
	--Only a handful are dumped: a car has over a hundred fixtures and dumping all of them deeply
	--would bury everything else. The first three show the SHAPE, and any fixture a prop marker
	--names shows the one that matters.
	do
		local fixtures = Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"), "Fixtures")

		if type(fixtures) == "table" then
			local wanted = { [1] = true, [2] = true, [3] = true }
			local text = DescriptionOf(CarCalculator)

			--Every `~prop:<id>,` in the description. The id is BeamNG's 0-based index into this
			--same list, so it is read here as id + 1.
			local at = 1

			while true do
				local from, to = string.find(text, "~prop:", at, true)

				if from == nil then
					break
				end

				local comma = string.find(text, ",", to + 1, true)

				if comma == nil then
					break
				end

				local id = tonumber(string.sub(text, to + 1, comma - 1))

				if id ~= nil then
					wanted[id + 1] = true
					dumpLines[#dumpLines + 1] =
						string.format("==== prop marker names fixture id %d (list index %d) ====",
							id, id + 1)
				end

				at = to + 1
			end

			--EVERY FIXTURE'S TYPE, one line each, so the list can be COUNTED.
			--
			--The number in a fixture mesh name (`..._EFT_3D_322_0`) is not the index into this
			--list - checked, twice. The next candidate is that it counts fixtures OF THAT TYPE,
			--or counts something else entirely, and neither can be tested without knowing what
			--type every fixture in the list is. One line each is cheap; the full record is not.
			--
			--Also worth watching: this car exports 74 fixture MESHES against about 300 fixtures,
			--because meshes are merged per material. If that is the whole story then no 1:1
			--mapping exists at all and a named prop has to be split out deliberately.
			do
				local count = 0
				local types = {}

				while true do
					local fixture = Sub(fixtures, count + 1)

					if fixture == nil then
						break
					end

					count = count + 1

					local kind = tostring(Sub(fixture, 14))
					types[#types + 1] = string.format("%d=%s", count, kind)

					if count > 2000 then
						break
					end
				end

				--IS THE TABLE SPARSE? This is the question the whole mapping turns on.
				--
				--The count above walks 1,2,3... and stops at the first hole, and `ipairs` -
				--which is what Automation's own exporter uses to number these - does exactly
				--the same. If the table has GAPS, both undercount, and the largest real index
				--could be far higher than the count suggests. That would explain the one number
				--that has refused to fit: fixture mesh names reach 572 on a car this walk says
				--has 351 fixtures.
				--
				--`#` and a `pairs` walk see a sparse table differently from the `while` above,
				--so printing all three answers the question outright.
				local hashCount = -1
				local pairsCount = 0
				local highestKey = 0

				if #fixtures ~= nil then
					hashCount = #fixtures
				end

				if pairs ~= nil then
					for k in pairs(fixtures) do
						pairsCount = pairsCount + 1

						if type(k) == "number" and k > highestKey then
							highestKey = k
						end
					end
				end

				dumpLines[#dumpLines + 1] = string.format(
					"==== fixtures: walk stops at %d, # says %d, pairs sees %d, highest key %d ====",
					count, hashCount, pairsCount, highestKey)

				--A MIRRORED FIXTURE IS ONE ENTRY AND TWO MESHES.
				--
				--This is the last candidate and it fits the arithmetic. Fixture mesh names run
				--0..572 - 573 slots, essentially contiguous - on a car whose fixture list has
				--exactly 351 dense entries. 573 = 351 + 222, so if 222 of them are mirrored and
				--each mirrored one yields a left AND a right mesh, the mesh index is counting
				--INSTANCES while the list holds DEFINITIONS. Automation's own exporter has a
				--whole function about `fixture[11] == true` for exactly this distinction.
				--
				--So this walks the list keeping a running instance number, spending one slot on
				--a plain fixture and two on a mirrored one, and prints the total. If the total
				--comes out at 573 the mapping is solved: instance index IS the mesh <n>, and a
				--prop marker's list position converts straight into it.
				local mirrored = 0
				local instances = 0
				local propInstance = {}

				--AUTOMATION'S OWN RULE, VERBATIM, not a paraphrase of it. Counting `[11] == true`
				--alone gave 259 mirrored and 610 instances against 573 slots - close enough to
				--show the idea was right and wrong enough to show the rule was not. Their
				--`ProcessMirroredFixtures` requires all three:
				--
				--    fixture[14] ~= "EFixtureType::EFT_EXHAUST"
				--    fixture[11] == true
				--    fixture[2] off the centreline by more than 0.001
				--
				--The last one is the point: a fixture sitting ON the centreline has no twin to
				--mirror, so it spends one slot however its flag reads.
				for i = 1, count do
					local fixture = Sub(fixtures, i)
					local offset = NumberOr(Sub(fixture, 2), 0)
					local isMirrored = Sub(fixture, 11) == true
						and tostring(Sub(fixture, 14)) ~= "EFixtureType::EFT_EXHAUST"
						and (offset < -0.001 or offset > 0.001)

					--Recorded BEFORE the increment: the instance number of this fixture's
					--first (or only) mesh.
					if wanted[i] then
						propInstance[i] = instances
					end

					instances = instances + 1

					if isMirrored then
						mirrored = mirrored + 1
						instances = instances + 1
					end
				end

				dumpLines[#dumpLines + 1] = string.format(
					--The measured side of this is in the geometry report, not here. It used to
					--quote one car's figures as though they were general, which is worse than
					--saying nothing.
					"==== %d fixtures, %d mirrored -> %d instances predicted ====",
					count, mirrored, instances)

				for i, slot in pairs(propInstance) do
					dumpLines[#dumpLines + 1] = string.format(
						"==== fixture %d (prop id %d) would be mesh index %d ====",
						i, i - 1, slot)
				end

				--EVERY FIXTURE'S MIRROR DATA, so the instance rule can be DERIVED rather than
				--guessed at a fourth time. One line each: position, type, the mirror flag, and
				--the lateral offset the flag is tested against.
				--
				--Aligned against the DLL's list of the mesh indices it actually receives (with
				--their types, printed in the geometry report), this pins the rule exactly - the
				--types act as landmarks, so a run of EDITTEXT on one side has to line up with a
				--run of EDITTEXT on the other.
				dumpLines[#dumpLines + 1] = string.format(
					"==== fixture detail, %d fixtures ====", count)

				for i = 1, count do
					local fixture = Sub(fixtures, i)
					local kind = tostring(Sub(fixture, 14))

					--EVERY FIELD, briefly. Which field says "placed freely in 3D" rather than "conforms
					--to the body" is not known yet - any category can be either (the user, 2026-12-01)
					--and the stamp must only cut conforming ones. Scalars are printed, tables shown as
					--{n} with their entry count, so the flag can be spotted by comparing fixtures.
					local fields = ""

					for f = 1, 24 do
						local value = Sub(fixture, f)

						if value ~= nil then
							local shown

							if type(value) == "table" then
								local n = 0
								for _ in pairs(value) do n = n + 1 end
								shown = "{" .. n .. "}"
							elseif type(value) == "number" then
								shown = string.format("%.4g", value)
							else
								shown = string.gsub(tostring(value), "EFixtureType::EFT_", "")
								if #shown > 24 then shown = string.sub(shown, 1, 24) end
							end

							fields = fields .. " [" .. f .. "]" .. shown
						end
					end

					dumpLines[#dumpLines + 1] = string.format(
						"%d %s m=%s off=%.4f |%s",
						i,
						string.gsub(kind, "EFixtureType::EFT_", ""),
						tostring(Sub(fixture, 11)),
						NumberOr(Sub(fixture, 2), 0),
						fields)
				end

				dumpLines[#dumpLines + 1] = ""

				dumpLines[#dumpLines + 1] = string.format(
					"==== fixture types, %d fixtures ====", count)

				--Packed several to a line: three hundred lines of "n=EFT_3D" is noise.
				local line = ""

				for i = 1, #types do
					line = line .. types[i] .. "  "

					if i % 6 == 0 then
						dumpLines[#dumpLines + 1] = line
						line = ""
					end
				end

				if line ~= "" then
					dumpLines[#dumpLines + 1] = line
				end

				dumpLines[#dumpLines + 1] = ""
			end

			for index in pairs(wanted) do
				local fixture = Sub(fixtures, index)

				if fixture ~= nil then
					dumpLines[#dumpLines + 1] =
						string.format("==== TrimInfo.Fixtures[%d] ====", index)
					dumpCount = 0
					DumpValue(string.format("Fixtures[%d]", index), fixture, 3)
					dumpLines[#dumpLines + 1] = ""
				end
			end
		end
	end

	--THE PROBES BELOW CALL AUTOMATION'S OWN METHODS, AND ONLY WHEN ASKED.
	--
	--They were written to answer questions - where boost lives, what an active wing does - and
	--both are answered and built. Left running on every export they were pure risk: there is
	--no pcall in the game, so a method that starts throwing after an Automation update would
	--take every car's export down with it, not just the dump. The plain table dump above stays,
	--because acTweaker and the offline tools read it; these two need `!probe!` in the car's
	--description.
	local probesWanted = string.find(string.lower(DescriptionOf(CarCalculator)), "!probe!", 1, true) ~= nil

	if not probesWanted then
		dumpLines[#dumpLines + 1] = ""
		dumpLines[#dumpLines + 1] = "==== method probes skipped - put !probe! in the description to run them ===="
	end

	--BOOST PRESSURE PROBE. Read this out of the next export before writing a line of turbo
	--code: right now the exporter bakes Automation's BOOSTED torque flat into power.lut, so
	--a turbo car has no lag, no spool and no boost gauge, and simply bolting a [TURBO_0]
	--section on would double the power because AC multiplies torque by (1 + boost).
	--
	--Undoing that needs boost per RPM, not the single PeakBoost figure already read. The
	--BeamNG exporter gets it from a pressure map indexed [throttle][rpm], so the data exists
	--- what is unknown is the path to it from here, whether it is a table or userdata, and
	--whether the numbers are absolute or gauge pressure. All three are answered by looking.
	--
	--Nothing here changes the export. It only writes what it finds into the dump.
	if probesWanted then
		local probe = {}

		--Sub() only indexes tables and this may well be userdata, so index through pcall
		local function Peek(parent, name)
			if parent == nil then
				return nil
			end

			local got = SafeCall(function() return parent[name] end)

			return got
		end

		local function Describe(path, value)
			probe[#probe + 1] = string.format("  %-46s %s", path, type(value))
		end

		local roots = { "EngineCalculator", "EngineInfo", "ModelInfo", "Results" }

		for i = 1, #roots do
			local at = Peek(CarCalculator, roots[i])
			Describe("CarCalculator." .. roots[i], at)

			if at ~= nil then
				--the reference names the binding "cpp", which may be a field or may not exist
				local cpp = Peek(at, "cpp")
				Describe("CarCalculator." .. roots[i] .. ".cpp", cpp)

				for _, holder in ipairs({ at, cpp }) do
					local fn = Peek(holder, "GetPressureMap")

					if type(fn) == "function" then
						probe[#probe + 1] = "  FOUND GetPressureMap on " .. roots[i]

						--try it as a method first, then as a plain function
						local map = SafeCall(fn, holder) or SafeCall(fn)

						if type(map) == "table" then
							local rows = 0
							for _ in pairs(map) do rows = rows + 1 end
							probe[#probe + 1] = "  rows (throttle steps): " .. tostring(rows)

							--dump the last row whole: that should be full throttle, and the
							--numbers themselves say whether this is absolute or gauge - an
							--idling turbo sitting near 101325 means absolute Pascals
							local last = map[rows] or map[rows - 1]

							if type(last) == "table" then
								local cells = {}
								for k = 1, 64 do
									if last[k] == nil then break end
									cells[#cells + 1] = string.format("%.0f", last[k])
								end
								probe[#probe + 1] = "  columns (rpm steps): " .. tostring(#cells)
								probe[#probe + 1] = "  full-throttle row: " .. table.concat(cells, ", ")
							else
								probe[#probe + 1] = "  last row is " .. type(last)
							end
						else
							probe[#probe + 1] = "  call returned " .. type(map)
						end
					end
				end
			end
		end

		--the reference also mentions Results.Restrictions[i].TurboCompFraction
		local restrictions = Peek(Peek(CarCalculator, "Results"), "Restrictions")
		Describe("CarCalculator.Results.Restrictions", restrictions)

		dumpLines[#dumpLines + 1] = ""
		dumpLines[#dumpLines + 1] = "==== BOOST PRESSURE PROBE ===="

		for i = 1, #probe do
			dumpLines[#dumpLines + 1] = probe[i]
		end

		dumpLines[#dumpLines + 1] = ""
	end

	--ACTIVE AERO PROBE. The GR3 has an active wing fitted and nothing in the export knows it.
	--
	--WHAT IS ALREADY CONFIRMED, from the GR3's own dump and needing no probe:
	--`TrimInfo.ActiveWing.ActiveWing` is a plain boolean and is `true` on that car, with
	--`ActiveWing.Name` reading `ActiveAero_Wing_Name` (`ActiveAero_None_Name` when nothing is
	--fitted). `TrimInfo.ActiveCooling` is a SECOND slot of the same family - active shutters
	--rather than a wing - and is `ActiveAero_None_Name` there. So "does this car have active
	--aero" is answerable today.
	--
	--WHAT IS NOT is the only thing that matters for physics: what the wing DOES. An active wing
	--has at least two states, and a single downforce figure cannot describe both. Three places
	--might hold the pair:
	--
	--1. `GetTotalEffectiveArea(mode)` takes a mode string. We pass "ACCELERATION" and the BeamNG
	--   exporter also asks for "CORNERING", so at least two exist and the game clearly evaluates
	--   the car more than once. If those two differ on the GR3 and agree on a car with no active
	--   wing, that difference IS the wing opening, measured rather than guessed. Every plausible
	--   mode name is tried because a wrong one costs nothing.
	--2. `CarParameters.WingsAcceleration` / `WingsBraking` / `WingsEconomy` - three tables seen in
	--   an earlier probe and never opened. Three names, three driving states, sitting next to the
	--   aero coefficients. If they carry per-wing angles and coefficients this is the whole
	--   answer, including WHICH wing moves - which is what the visual side will need.
	--3. `AccelerationDetails.Braking[i]` - the BeamNG exporter reads tyre forces out of it, so it
	--   is a per-point simulation trace. If it carries aero per point, the wing's behaviour can
	--   be read off directly.
	--
	--Nothing here changes the export. It only writes what it finds.
	if probesWanted then
		local probe = {}

		local function Peek(parent, name)
			if parent == nil then
				return nil
			end

			return SafeCall(function() return parent[name] end)
		end

		local Trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")

		probe[#probe + 1] = "-- is active aero fitted --"

		for _, slot in ipairs({ "ActiveWing", "ActiveCooling" }) do
			local at = Sub(Trim, slot)

			probe[#probe + 1] = string.format("  %-16s Name=%s  ActiveWing=%s  ActiveCooling=%s",
				slot, tostring(Sub(at, "Name")), tostring(Sub(at, "ActiveWing")),
				tostring(Sub(at, "ActiveCooling")))
		end

		probe[#probe + 1] = string.format("  InclinationFront=%s  InclinationRear=%s",
			tostring(Sub(Trim, "InclinationFront")), tostring(Sub(Trim, "InclinationRear")))
		probe[#probe + 1] = string.format("  FrontDownForce=%s  RearDownForce=%s",
			tostring(Sub(Sub(Trim, "Results"), "FrontDownForce")),
			tostring(Sub(Sub(Trim, "Results"), "RearDownForce")))

		--EVERY MODE NAME WORTH TRYING. Two are known to be accepted; the rest are the words
		--Automation uses elsewhere for driving states. A rejected name returns nil or errors
		--inside SafeCall, so a wrong guess is free and a right one is the whole answer.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- GetTotalEffectiveArea(mode), CdA in square metres --"

		local modes = { "ACCELERATION", "CORNERING", "BRAKING", "ECONOMY", "TOPSPEED",
			"TOP_SPEED", "MAXSPEED", "CRUISE", "DEFAULT", "NORMAL", "DRAG", "DOWNFORCE",
			"HIGHSPEED", "LOWSPEED", "STRAIGHT", "COMFORT", "SPORTINESS", "" }
		local baseline = nil

		for i = 1, #modes do
			local area = SafeCall(CarCalculator.GetTotalEffectiveArea, CarCalculator, modes[i])
			local label = modes[i]

			if label == "" then
				label = "(empty)"
			end

			if IsNumber(area) then
				if baseline == nil then
					baseline = area
				end

				probe[#probe + 1] = string.format("  %-14s %.6f   (%.2f%% of ACCELERATION)",
					label, area, 100 * area / baseline)
			else
				probe[#probe + 1] = string.format("  %-14s %s", label, type(area))
			end
		end

		--A MODE THE FUNCTION REJECTS MUST LOOK DIFFERENT FROM ONE IT IGNORES. If nonsense comes
		--back with the same number as ACCELERATION then the argument is being thrown away and
		--every reading above is the same reading, which would make the whole table meaningless.
		local nonsense = SafeCall(CarCalculator.GetTotalEffectiveArea, CarCalculator, "NOT_A_MODE")

		probe[#probe + 1] = "  control: mode NOT_A_MODE gives " .. tostring(nonsense)
		probe[#probe + 1] = "  (if that equals ACCELERATION the argument is being ignored and"
		probe[#probe + 1] = "   every reading above is the same reading)"

		--THE THREE WINGS TABLES, WHOLE. Three levels because a per-wing list of angles would
		--sit one or two down from the name.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- CarParameters, aero fields and the Wings* tables --"

		local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)

		if type(carParameters) ~= "table" then
			probe[#probe + 1] = "  GetCarParameters returned " .. type(carParameters)
		else
			local function Walk(path, value, depth)
				local kind = type(value)

				if kind == "table" and depth > 0 then
					local empty = true

					SafeCall(function()
						for k, v in pairs(value) do
							empty = false
							Walk(path .. "." .. tostring(k), v, depth - 1)
						end
						return true
					end)

					if empty then
						probe[#probe + 1] = "  " .. path .. "  [table, empty]"
					end
				elseif kind == "table" then
					probe[#probe + 1] = "  " .. path .. "  [table]"
				elseif kind ~= "function" then
					probe[#probe + 1] = string.format("  %s = %s", path, tostring(value))
				end
			end

			SafeCall(function()
				for k, v in pairs(carParameters) do
					local name = tostring(k)
					local lower = string.lower(name)

					if string.find(lower, "wing", 1, true) ~= nil
						or string.find(lower, "aero", 1, true) ~= nil
						or string.find(lower, "downforce", 1, true) ~= nil
						or string.find(lower, "lift", 1, true) ~= nil
						or string.find(lower, "bodycl", 1, true) ~= nil
						or string.find(lower, "bodycd", 1, true) ~= nil
						or string.find(lower, "drag", 1, true) ~= nil
						or string.find(lower, "area", 1, true) ~= nil then
						Walk("CarParameters." .. name, v, 3)
					end
				end
				return true
			end)
		end

		--WHICH STATE `Results.FrontDownForce` / `RearDownForce` DESCRIBE.
		--
		--Automation's own Downforce graph draws FOUR curves - Front, Front Active, Rear, Rear
		--Active - so it holds a passive and an active figure per axle, while `Results` carries
		--exactly one pair. Read off that graph on the GR3 the passive pair is almost 1:1
		--(front and rear overlap) and the active pair is about 1.64 rear-to-front. **Our pair is
		--1.635**, which matches the ACTIVE curves and not the passive ones - and the ratio is
		--independent of the speed axis, so it survives the graph being eyeballed. Solving the
		--magnitude for a reference speed then agrees between the two axles to within a km/h at
		--every plausible axis extent, which is the cross-check that says the pairing is right
		--rather than a coincidence.
		--
		--IF THAT IS TRUE THE RESTING DOWNFORCE IS CURRENTLY TOO HIGH, and the lut then scales it
		--UP again for braking, so the error compounds at exactly the moment the car has most of
		--it. Worth fixing, and not worth fixing off a screenshot - hence this.
		--
		--WHAT IS BEING LOOKED FOR is whatever the graph is drawn from. `Results` holds one pair
		--and nothing else in the dump carries a second, so it is either a method or a curve table.
		--Every callable on CarCalculator is listed by name, then the ones whose names suggest aero
		--are tried both bare and with each mode string.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- callables on CarCalculator, and any that look aerodynamic --"

		do
			local seen = {}
			local names = {}

			local function Collect(holder, label)
				if holder == nil then
					return
				end

				SafeCall(function()
					for k, v in pairs(holder) do
						local name = tostring(k)

						if type(v) == "function" and not seen[name] then
							seen[name] = true
							names[#names + 1] = name
						end
					end
					return true
				end)
			end

			Collect(CarCalculator, "CarCalculator")

			--A userdata-backed object keeps its methods on a metatable rather than on itself.
			local meta = SafeCall(function() return getmetatable(CarCalculator) end)

			if type(meta) == "table" then
				Collect(meta, "metatable")
				Collect(Sub(meta, "__index"), "metatable.__index")
			end

			table.sort(names)

			--THE AERODYNAMIC ONES FIRST AND ON THEIR OWN. The full list runs to several hundred
			--names once the metatable is included, and the handful that matter would be lost in
			--it. Listed, never called - see the note below.
			local interesting = {}

			for i = 1, #names do
				local lower = string.lower(names[i])

				if string.find(lower, "down", 1, true) ~= nil
					or string.find(lower, "aero", 1, true) ~= nil
					or string.find(lower, "wing", 1, true) ~= nil
					or string.find(lower, "lift", 1, true) ~= nil
					or string.find(lower, "drag", 1, true) ~= nil then
					interesting[#interesting + 1] = names[i]
				end
			end

			probe[#probe + 1] = "  aerodynamic: " .. table.concat(interesting, ", ")
			probe[#probe + 1] = "  " .. tostring(#names) .. " callables in all:"

			for i = 1, #names, 6 do
				local row = {}

				for j = i, math.min(i + 5, #names) do
					row[#row + 1] = names[j]
				end

				probe[#probe + 1] = "    " .. table.concat(row, ", ")
			end

			--AND THE ONE THAT DRAWS THE GRAPH, CALLED THE ONLY WAY THAT IS KNOWN TO BE SAFE.
			--
			--`BuildDownforceGraph` is in that list, which is the answer to where the four curves
			--come from. It is NOT called speculatively: the previous version of this probe called
			--every aerodynamic-looking name with every mode string, and
			--`BuildDownforceGraph(self, "ACCELERATION")` threw inside Automation's own code -
			--`CCarCalculator_Threads.lua:449: attempt to index field 'Acceleration' (a nil value)`
			--- which killed the export outright, because SafeCall cannot catch anything here.
			--
			--The same crash log is what makes this call safe: the loop died on its SECOND
			--argument, so the FIRST - the bare `self` call with no argument at all - had already
			--returned without error. That is the only form tried here, and nothing else is called.
			--Whatever it returns is dumped whole, which is how the next argument gets chosen: by
			--reading what came back, not by guessing again.
			local graph = SafeCall(function()
				local fn = CarCalculator.BuildDownforceGraph

				if type(fn) ~= "function" then
					return nil
				end

				return fn(CarCalculator)
			end)

			probe[#probe + 1] = ""
			probe[#probe + 1] = "-- BuildDownforceGraph(self), bare - the only call proven safe --"

			local function Walk(path, value, depth)
				local kind = type(value)

				if kind == "table" and depth > 0 then
					local empty = true

					SafeCall(function()
						for k, v in pairs(value) do
							empty = false
							Walk(path .. "." .. tostring(k), v, depth - 1)
						end
						return true
					end)

					if empty then
						probe[#probe + 1] = "  " .. path .. "  [table, empty]"
					end
				elseif kind == "table" then
					probe[#probe + 1] = "  " .. path .. "  [table]"
				else
					probe[#probe + 1] = string.format("  %s = %s", path, tostring(value))
				end
			end

			Walk("BuildDownforceGraph()", graph, 4)
		end

		--AND THE WHOLE OF Results, FLAT. The graph's second pair may simply be a field the depth-3
		--walk above never reached, or one whose name does not contain "downforce" at all.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- every key in TrimInfo.Results that is a number --"

		do
			local Results = Sub(Trim, "Results")
			local flat = {}

			SafeCall(function()
				for k, v in pairs(Results) do
					if type(v) == "number" then
						flat[#flat + 1] = string.format("%s=%.5f", tostring(k), v)
					end
				end
				return true
			end)

			table.sort(flat)

			for i = 1, #flat, 4 do
				local row = {}

				for j = i, math.min(i + 3, #flat) do
					row[#row + 1] = flat[j]
				end

				probe[#probe + 1] = "  " .. table.concat(row, "   ")
			end
		end

		--THE DIFFERENTIAL AND GEARBOX, AS AUTOMATION NAMES THEM.
		--
		--`DIFF_SETTINGS` is keyed by name and an unmatched one falls through to a GEARED LSD, not
		--to open - so a differential we cannot name is silently given a 45% power lock. That is
		--invisible in the output because every row looks plausible.
		--
		--**`Diff_Standard_Name` IS EXACTLY THAT CASE.** Five of fourteen exported cars carry it and
		--the table has no row for it, so they are all being given 0.45/0.25/30. The table's
		--`Diff_Open_Name` has never matched anything. Automation's UI lists seven differentials and
		--we have now seen five keys - Standard, ClutchedLSD, ClutchedRaceLSD, ElecLSD, Locker - so
		--Standard is almost certainly Open by elimination, but "almost certainly" is not enough to
		--turn five road cars open on, because that is a large handling change.
		--
		--Printed with the Description and Tutorial, which is how `FuelSystemType` was confirmed -
		--its Tutorial read "Carburettor" in plain words.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- differential and gearbox, as Automation names them --"

		do
			local gearbox = Sub(Trim, "Gearbox")

			for _, path in ipairs({ "Differential", "Type" }) do
				local at = Sub(gearbox, path)

				probe[#probe + 1] = string.format("  %-13s %-30s %s / %s", path,
					tostring(Sub(at, "Name")), tostring(Sub(at, "Tutorial")),
					tostring(Sub(at, "Description")))
			end

			local diffName = tostring(Sub(Sub(gearbox, "Differential"), "Name"))

			--GUARDED. DIFF_SETTINGS is a file-scope local reached here as an upvalue; if that
			--ever stops being true it becomes a nil global, and indexing nil would take the
			--whole export down rather than printing a wrong line - there is no pcall here.
			local rows = DIFF_SETTINGS

			probe[#probe + 1] = string.format("  -> %s",
				(type(rows) == "table" and rows[diffName] ~= nil)
					and "a row exists for this differential"
					or "NO ROW - falling through to the geared-LSD default 0.45/0.25/30")
			probe[#probe + 1] = string.format("  -> gearbox read as %s",
				GearboxKindOf(Sub(Sub(gearbox, "Type"), "Name")))
		end

		--THE FUEL SYSTEM, AS AUTOMATION NAMES IT.
		--
		--`FuelSystemIsCarburetted` matches on "Carb", inferred from Automation's `FuelSys_<type>_`
		--convention - only the INJECTION spellings have ever been seen in a dump. Printed here so
		--the real carburettor keys turn up the first time one is exported, and so a guess that
		--does not match says so in words rather than by quietly giving every car the injection
		--geometry.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- fuel system, as Automation names it --"

		do
			local mi = Sub(Sub(Trim, "EngineInfo"), "ModelInfo")

			for _, path in ipairs({ "FuelSystemType", "IntakeManifold", "Intake" }) do
				local at = Sub(mi, path)

				probe[#probe + 1] = string.format("  %-16s %-34s %s", path,
					tostring(Sub(at, "Name")), tostring(Sub(at, "Tutorial")))
			end

			probe[#probe + 1] = string.format("  -> read as %s",
				FuelSystemIsCarburetted(mi) and "CARBURETTED (6 inch runners)"
					or "injected (8 inch runners)")
		end

		--WHAT THE SPRING AND DAMPER CHOICE ACTUALLY CHANGES.
		--
		--Automation offers six spring types, four damper types and four sway bars. **AC has no
		--active or adaptive suspension at all** - zero hits for any such key across 918 installed
		--cars - so Adaptive and Semi Active have nowhere to go. The one thing AC CAN express and
		--we do not is `PROGRESSIVE_SPRING_RATE`, hardcoded to 0 while this car has Progressive
		--springs fitted.
		--
		--BEFORE WRITING ANYTHING, THE QUESTION IS WHETHER THE CHOICE IS ALREADY IN THE NUMBERS.
		--The blocks Automation exposes for these parts are SCORING data - `Comfort 1.02`,
		--`SoftnessBonus 1`, `Sportiness 1.01`, grades - not physics. The rates the exporter
		--writes come from `SuspensionDetails` and `CachedSuspension` instead, and those are
		--driven by a stiffness SLIDER that is separate from the type. If the type feeds into them
		--the effect already arrives for free; if it does not, the choice is invisible today.
		--
		--`SuspensionDetails.Front/Rear` sit one level below the depth the walk above reaches, so
		--they printed as `[table]` and nobody could see either way. Printed flat here. A table
		--walk, so it cannot throw.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- suspension: the parts chosen, and the numbers they might drive --"

		do
			for _, part in ipairs({ "Springs", "Dampers", "SwayBars" }) do
				local at = Sub(Trim, part)

				probe[#probe + 1] = string.format("  %-9s %-28s softness=%s comfort=%s sport=%s",
					part, tostring(Sub(at, "Name")), tostring(Sub(at, "SoftnessBonus")),
					tostring(Sub(at, "Comfort")), tostring(Sub(at, "Sportiness")))
			end

			local details = Sub(Trim, "SuspensionDetails")

			for _, axle in ipairs({ "Front", "Rear" }) do
				local side = Sub(details, axle)
				local flat = {}

				SafeCall(function()
					for k, v in pairs(side) do
						if type(v) ~= "table" and type(v) ~= "function" then
							flat[#flat + 1] = string.format("%s=%s", tostring(k), tostring(v))
						end
					end
					return true
				end)

				table.sort(flat)

				for i = 1, #flat, 3 do
					local row = {}

					for j = i, math.min(i + 2, #flat) do
						row[#row + 1] = flat[j]
					end

					probe[#probe + 1] = string.format("  %-6s %s", axle, table.concat(row, "   "))
				end
			end

			--And the case the spring rate is actually read from.
			local caseA = Sub(Sub(Trim, "CachedSuspension"), "CaseA")
			local flat = {}

			SafeCall(function()
				for k, v in pairs(caseA) do
					if type(v) ~= "table" and type(v) ~= "function" then
						flat[#flat + 1] = string.format("%s=%s", tostring(k), tostring(v))
					end
				end
				return true
			end)

			table.sort(flat)

			for i = 1, #flat, 3 do
				local row = {}

				for j = i, math.min(i + 2, #flat) do
					row[#row + 1] = flat[j]
				end

				probe[#probe + 1] = "  CaseA  " .. table.concat(row, "   ")
			end
		end

		--EVERY `~prop:` MARKER AND WHAT IT RESOLVED TO.
		--
		--A marker names a POSITION in the fixture list, and the number Automation shows labels the
		--box BELOW it, so the parser adds one. That correction is invisible and it is the thing
		--most likely to be wrong after a fixture has been added: adding a wing renumbers nothing
		--below it, but it does mean the number the user read off the panel and the position the
		--exporter lands on have to be checked rather than assumed.
		--
		--`mesh` is the answer that matters. A marker that resolves to nil names nothing the DLL
		--can turn, and every downstream file quietly skips it - which looks exactly like a feature
		--that has not been written yet. Printed here so the two cannot be confused.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- ~prop: markers, and the fixture each one landed on --"

		do
			local markers = SafeCall(PropMarkers, CarCalculator)

			if type(markers) ~= "table" or #markers == 0 then
				probe[#probe + 1] = "  none"
			else
				for i = 1, #markers do
					local m = markers[i]
					local pivot = m.pivot

					probe[#probe + 1] = string.format(
						"  %-14s marked %d -> list position %d, mesh %s, axis %d, swing %.1f deg",
						m.name, m.position - 1, m.position, tostring(m.mesh), m.axis,
						m.swing * m.sign)

					if type(pivot) == "table" then
						probe[#probe + 1] = string.format(
							"                 pivot %.2f, %.2f, %.2f cm   mirrored=%s",
							NumberOr(pivot.x, 0), NumberOr(pivot.y, 0), NumberOr(pivot.z, 0),
							tostring(pivot.mirrored))
					end

					--The fixture it actually landed on, named and typed, so a marker that is one
					--out says so in words rather than in a mesh index nobody can check by eye.
					local fixtures = Sub(Sub(Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo"),
						"Fixtures"), m.position)

					if type(fixtures) == "table" then
						probe[#probe + 1] = string.format(
							"                 fixture is %s  %s",
							tostring(Sub(fixtures, 14)), tostring(Sub(fixtures, 25)))
					else
						probe[#probe + 1] = "                 NO FIXTURE at that position"
					end
				end
			end
		end

		--WHAT PROTECTION EXISTS, WHICH DECIDES EVERYTHING THAT CAN BE PROBED AFTER THIS.
		--
		--A crash inside a probe does not lose the probe, it loses the ENTIRE EXPORT: `Files` is
		--assembled and returned at the end of DoExport, so nothing at all reaches disk. That is
		--why `BuildDownforceGraph(self, "ACCELERATION")` cost a whole round. Every call below is
		--therefore either a plain table walk or a `type()` read - **nothing is invoked**.
		--
		--The one question worth more than any single value: **is there a protected-call primitive
		--in this sandbox at all?** `pcall` is known absent - SafeCall's own fallback proves it -
		--but `xpcall` was never checked, and neither was anything else. If one of these exists,
		--SafeCall can be taught to use it and every remaining question about the aero API becomes
		--free to ask. Reading a global's type cannot fail, so this costs nothing to find out.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- what the sandbox provides (types only, nothing is called) --"

		do
			local wanted = { "pcall", "xpcall", "select", "getmetatable", "setmetatable",
				"rawget", "rawset", "rawequal", "error", "assert", "next", "unpack",
				"load", "loadstring", "dofile", "require", "coroutine", "debug", "os", "io" }
			local row = {}

			for i = 1, #wanted do
				row[#row + 1] = string.format("%s=%s", wanted[i], type(_G and _G[wanted[i]]))

				if #row == 5 then
					probe[#probe + 1] = "  " .. table.concat(row, "   ")
					row = {}
				end
			end

			if #row > 0 then
				probe[#probe + 1] = "  " .. table.concat(row, "   ")
			end

			--**AND THAT IS EXACTLY WHAT HAPPENED - THE ROWS ABOVE ARE WORTHLESS.** `_G` is nil in
			--this sandbox, so `_G and _G[name]` is nil for every name and all twenty read back as
			--"nil" whether the global exists or not. Proof they are artifacts rather than facts:
			--`getmetatable` reads nil up there, yet the enumeration above CALLS it and the export
			--does not die. **Only the line below is evidence**, because it reads the globals
			--directly rather than through a table that is not there.
			--
			--Kept rather than deleted because the rows are already written into old dumps and
			--someone will read them; the warning has to sit next to them.
			probe[#probe + 1] = string.format("  _G=%s  (so every row above is an artifact)", type(_G))
			probe[#probe + 1] = string.format(
				"  READ DIRECTLY: pcall=%s xpcall=%s select=%s error=%s assert=%s",
				type(pcall), type(xpcall), type(select), type(error), type(assert))
			probe[#probe + 1] = string.format(
				"  READ DIRECTLY: getmetatable=%s next=%s rawget=%s unpack=%s tostring=%s",
				type(getmetatable), type(next), type(rawget), type(unpack), type(tostring))
		end

		--CarParameters WHOLE, not just the fields whose names mention aero.
		--
		--The last round filtered by name and found the Wings tables, but a downforce figure that
		--does not have "downforce" in its key would have been filtered straight out. Two levels
		--over everything, which is a table walk and cannot throw.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- CarParameters, every key, two levels --"

		do
			local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
			local flat = {}

			SafeCall(function()
				for k, v in pairs(carParameters) do
					if type(v) == "table" then
						flat[#flat + 1] = tostring(k) .. "=[table]"
					elseif type(v) ~= "function" then
						flat[#flat + 1] = string.format("%s=%s", tostring(k), tostring(v))
					end
				end
				return true
			end)

			table.sort(flat)

			for i = 1, #flat, 3 do
				local row = {}

				for j = i, math.min(i + 2, #flat) do
					row[#row + 1] = flat[j]
				end

				probe[#probe + 1] = "  " .. table.concat(row, "   ")
			end
		end

		--THE SIMULATION TRACES: CHANNEL NAMES, AND ONLY THE NAMES.
		--
		--`AccelerationDetails` holds the runs Automation uses for its own figures. The LAST round
		--printed two entries per run whole and produced 30 KB of numbers, because the shape is not
		--what was assumed: a run is not a list of points with fields, it is a table of CHANNELS -
		--`Braking.F_xf_st`, `Acceleration.Speed` - each holding a couple of hundred steps. Two
		--channels chosen arbitrarily by `pairs` came out with every step attached, and the channel
		--NAMES, which are the actual question, were never listed.
		--
		--So: every channel name for every run, with its length and its first value, and nothing
		--else. If a downforce channel exists it will be in that list; if it is not there, the
		--traces are the wrong place to look and this closes the question for good.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- AccelerationDetails: channel names per run, no values --"

		do
			local details = SafeCall(function() return CarCalculator.AccelerationDetails end)

			SafeCall(function()
				for runName, run in pairs(details) do
					local channels = {}

					for channel, series in pairs(run) do
						local count = 0
						local first = series

						if type(series) == "table" then
							for _, v in pairs(series) do
								count = count + 1

								if count == 1 then
									first = v
								end
							end

							channels[#channels + 1] = string.format("%s(%d)", tostring(channel), count)
						else
							channels[#channels + 1] = string.format("%s=%s",
								tostring(channel), tostring(first))
						end
					end

					table.sort(channels)
					probe[#probe + 1] = "  " .. tostring(runName) .. ": "
						.. table.concat(channels, "  ")
				end
				return true
			end)
		end

		--**THE DOWNFORCE CURVE, MEASURED, PER STATE.** This is the whole question answered.
		--
		--`Acceleration` and `Braking` both carry a `DownForce` channel alongside `Speed`, and the
		--two runs ARE the two aerodynamic states - a car accelerating has its wing flat and a car
		--braking has it deployed, which is what the mode names meant all along. So the deployment
		--factor is not something to infer from wing areas or read off a screenshot: it is
		--`Braking.DownForce` against `Acceleration.DownForce` at the same speed.
		--
		--`WeightDistribution` is sampled with them because `DownForce` is the car total and the
		--exporter needs it per axle. Downforce landing on one axle moves the distribution, so the
		--two channels together should give the split without needing a third source.
		--
		--A TABLE WALK, so it cannot throw - which matters, because there is no `pcall` here and a
		--throw costs the entire export.
		--
		--Sampled rather than dumped: these run to 266 steps and the curve is a parabola in speed,
		--so ten points fix it completely and the eleventh is noise.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- DownForce against Speed, sampled, per run --"

		do
			local details = SafeCall(function() return CarCalculator.AccelerationDetails end)

			for _, runName in ipairs({ "Acceleration", "Braking", "InfBraking", "TopSpeedBraking" }) do
				local run = Sub(details, runName)

				if type(run) ~= "table" then
					probe[#probe + 1] = "  " .. runName .. ": " .. type(run)
				else
					local speed = Sub(run, "Speed")
					local force = Sub(run, "DownForce")
					local share = Sub(run, "WeightDistribution")

					--Counted by walking rather than with `#`, because nothing here has shown
					--whether these are 1-based arrays or maps with integer-looking keys.
					local count = 0

					SafeCall(function()
						for _ in pairs(speed) do count = count + 1 end
						return true
					end)

					probe[#probe + 1] = string.format("  %s, %d steps:", runName, count)

					local step = count / 10

					if step < 1 then
						step = 1
					end

					local at = 1

					while at <= count do
						local i = at - at % 1

						probe[#probe + 1] = string.format(
							"    [%d] speed=%s  downforce=%s  weightdist=%s",
							i, tostring(Sub(speed, i)), tostring(Sub(force, i)),
							tostring(Sub(share, i)))

						at = at + step
					end
				end
			end
		end

		--AND THE LIPS TABLE, which sits beside the three Wings tables in CarParameters and was
		--never opened. `GetLipDownforceArea` exists as a method name too, so Automation treats a
		--lip as its own kind of aerodynamic device rather than as a wing - and the GR3's front
		--devices are lips. A table walk, so it cannot throw.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- CarParameters.Lips --"

		do
			local carParameters = SafeCall(CarCalculator.GetCarParameters, CarCalculator)
			local lips = Sub(carParameters, "Lips")

			if type(lips) ~= "table" then
				probe[#probe + 1] = "  " .. type(lips)
			else
				SafeCall(function()
					for k, lip in pairs(lips) do
						if type(lip) == "table" then
							local fields = {}

							for field, value in pairs(lip) do
								fields[#fields + 1] = tostring(field) .. "=" .. tostring(value)
							end

							table.sort(fields)
							probe[#probe + 1] = "  Lips[" .. tostring(k) .. "]  "
								.. table.concat(fields, "  ")
						else
							probe[#probe + 1] = "  Lips[" .. tostring(k) .. "] = " .. tostring(lip)
						end
					end
					return true
				end)
			end
		end

		--THE SIMULATION TRACE. Shape only - it is long, and what is wanted is whether an aero
		--column exists in it at all.
		probe[#probe + 1] = ""
		probe[#probe + 1] = "-- AccelerationDetails: shape, and the keys of one sample point --"

		local details = Peek(CarCalculator, "AccelerationDetails")

		if type(details) ~= "table" then
			probe[#probe + 1] = "  " .. type(details)
		else
			SafeCall(function()
				for k, v in pairs(details) do
					local count = 0

					if type(v) == "table" then
						SafeCall(function()
							for _ in pairs(v) do count = count + 1 end
							return true
						end)
					end

					probe[#probe + 1] = string.format("  AccelerationDetails.%-12s %s, %d entries",
						tostring(k), type(v), count)

					local sample = Peek(v, 10)

					if type(sample) == "table" then
						local keys = {}

						SafeCall(function()
							for kk, vv in pairs(sample) do
								keys[#keys + 1] = tostring(kk) .. "=" .. tostring(vv)
							end
							return true
						end)

						probe[#probe + 1] = "      [10] " .. table.concat(keys, "  ")
					end
				end
				return true
			end)
		end

		dumpLines[#dumpLines + 1] = ""
		dumpLines[#dumpLines + 1] = "==== ACTIVE AERO PROBE ===="

		for i = 1, #probe do
			dumpLines[#dumpLines + 1] = probe[i]
		end

		dumpLines[#dumpLines + 1] = ""
	end

	Files["automation_api_dump.txt"] = JoinLines(dumpLines)

	--HOW MUCH OF THE ENGINE THE CABIN LETS THROUGH.
	--
	--Assetto Corsa muffles the interior with a SECOND, separately authored recording inside
	--the FMOD bank - engine_int against engine_ext - and that is real filtering. CSP's
	--loose-file audio events have no filter at all, only a volume multiplier per camera, so
	--with one sample set the only interior muffling available is "quieter". That is a
	--limitation to work within rather than one to fix here.
	--
	--What CAN be done is stop using one number for every car. A luxury cabin is lined with
	--sound deadening and a stripped-out sports interior is not, and Automation says which:
	--
	--    TrimInfo.Interior.Name        Interior_Premium_Name and friends
	--    TrimInfo.Results.Convertible  and this is a FRACTION, not a flag - one of the
	--                                  exported cars reads 0.75, a partly open body
	--
	--A convertible has no roof between the engine and the driver's ear, so it blends toward
	--the exterior level rather than getting its own rung. Fully open means the cabin muffles
	--nothing, which is the correct answer rather than an approximation.
	--
	--Written for acTweaker's sound job rather than used here, because the CSP script that
	--consumes it is generated there. Values are read off the car; the mapping between an
	--interior type and a volume is a judgement, and the file says so.
	do
		--ITS OWN PATH, not the TrimInfo local further up: that one lives inside a do-block
		--which closes long before this point, so referencing it here read a nil GLOBAL and
		--the interior came back unrecognised on every car. It failed to the neutral default
		--and said so in the generated file, which is why it was visible at all rather than
		--quietly wrong - but it was still wrong on every car exported since.
		local trim = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
		local interior = tostring(Sub(Sub(trim, "Interior"), "Name"))
		local open = NumberOr(Sub(Sub(trim, "Results"), "Convertible"), 0)
		local volume, why = 0.40, "unrecognised interior, so the neutral default"

		if string.find(interior, "Luxury", 1, true) ~= nil then
			volume, why = 0.30, "a luxury cabin, heavily deadened"
		elseif string.find(interior, "Premium", 1, true) ~= nil then
			volume, why = 0.34, "a premium cabin, well deadened"
		elseif string.find(interior, "Standard", 1, true) ~= nil then
			volume, why = 0.42, "a standard cabin"
		elseif string.find(interior, "Basic", 1, true) ~= nil then
			volume, why = 0.50, "a basic cabin, little deadening"
		elseif string.find(interior, "Sport", 1, true) ~= nil
			or string.find(interior, "Race", 1, true) ~= nil
			or string.find(interior, "Track", 1, true) ~= nil then
			volume, why = 0.60, "a sports interior, stripped rather than lined"
		--BEFORE THE PLAIN "Light" TEST, because SuperLight contains it. Checked the other way
		--round, the most stripped interior Automation offers would score as the milder one.
		elseif string.find(interior, "SuperLight", 1, true) ~= nil then
			volume, why = 0.68, "stripped to save weight, with no lining at all"
		elseif string.find(interior, "Light", 1, true) ~= nil then
			volume, why = 0.62, "a lightweight interior, most of the lining gone"
		end

		if open > 0.01 then
			local roofed = volume
			volume = volume + (1.0 - volume) * math.min(1.0, open)
			why = string.format("%s, then opened %.0f%% toward the exterior level "
				.. "(%.2f roofed)", why, open * 100.0, roofed)
		end

		--HOW LOUD THE CAR IS FROM OUTSIDE, which until now was the same for every car:
		--acTweaker normalises each set to one fixed peak, so a deadened luxury cruiser and a
		--stripped racer arrived equally loud.
		--
		--Automation answers this directly, and better than we were guessing it. Our muffler
		--ladder counts SILENCER STAGES, and by that measure an exported I6 with six stages
		--should be the quietest car we have - but Automation reports it as the LOUDEST of the
		--three, because it also accounts for muffler types, headers, intake and block
		--material. So the ladder keeps deciding TIMBRE, which impulse response to use, and
		--loudness comes from here instead.
		--
		--    Results.Noise         what this engine actually makes
		--    Results.MaxBaseNoise  what it would make with nothing fitted
		--
		--The RATIO of the two is used rather than Noise alone, so it is self-normalising: a
		--big engine has a high ceiling and a small one does not, and what matters is how much
		--of its potential escapes. Measured: 0.325 and 0.335 on two quiet cars, 0.469 on the
		--loud one.
		local engineResults = Sub(Sub(Sub(trim, "EngineInfo"), "ModelInfo"), "Results")
		local noise = NumberOr(Sub(engineResults, "Noise"), 0)
		local maxNoise = NumberOr(Sub(engineResults, "MaxBaseNoise"), 0)
		local exterior, exteriorWhy = 1.0, "no noise figure, so left at full"

		if noise > 0 and maxNoise > 0 then
			local escaped = noise / maxNoise

			--A JUDGEMENT, like the interior ladder above, and anchored on only three cars.
			--0.47 is the loudest of them and keeps today's level; quieter cars come down from
			--there. Floored so nothing becomes inaudible.
			exterior = escaped / 0.47

			if exterior > 1.0 then
				exterior = 1.0
			elseif exterior < 0.60 then
				exterior = 0.60
			end

			exteriorWhy = string.format("%.1f of a possible %.1f escapes, so %.0f%% as loud "
				.. "as the noisiest car measured", noise, maxNoise, exterior * 100.0)
		end

		--AN ELECTRIC CAR IS ALMOST SILENT, and everything above measured the wrong thing.
		--
		--`Noise` and `MaxBaseNoise` are Automation's figures for an ENGINE and its exhaust -
		--how much of the combustion escapes past the mufflers. On a car with neither, that is a
		--number about parts it does not have, and the 0.60 floor beneath it guarantees the
		--result can never be quiet however the sum comes out.
		--
		--A drive unit is roughly 13 dB below an engine as a source, which is a factor of about
		--0.22 in amplitude - and it is why electric cars are required by law to ADD a noise at
		--low speed. Applied to both figures rather than replacing them, because the interior
		--ladder still means something: a stripped race shell passes more of whatever there is
		--than a lined saloon does.
		--
		--AC SUPPLIES TYRE AND WIND SEPARATELY, so this only has to cover the drive unit. That
		--is the whole reason it can go this low without the car going silent - at speed the
		--sound of an electric car mostly IS its tyres, and those are already playing.
		if CarIsElectric(CarCalculator) then
			exterior = exterior * ELECTRIC_QUIET
			volume = volume * ELECTRIC_QUIET
			exteriorWhy = string.format("electric - %.0f%% of what an engine would be, "
				.. "the drive unit being about 13 dB quieter than one", ELECTRIC_QUIET * 100.0)
			why = "electric: " .. tostring(why)
		end

		Data["AC_ExteriorSound"] = string.format("%.2f - %s", exterior, exteriorWhy)

		--WHAT IS FORCING THE AIR IN, which nothing here has ever asked before.
		--
		--The only aspiration test in this file was `PeakBoost > 0`, and everything that
		--passed was tagged "turbo" - so a supercharged car has always been labelled as a
		--turbocharged one. Automation says which it is and always has; it was simply never
		--read.
		--
		--It matters for sound more than for the tag. A supercharger is belt-driven, so its
		--whine tracks RPM and is there the moment the engine is running. A turbo is driven by
		--exhaust flow, so it tracks BOOST, arrives late, and lets go with a blow-off when the
		--throttle shuts. Playing one for the other is worse than playing neither.
		local peakBoost = NumberOr(Sub(engineResults, "PeakBoost"), 0)
		local boostRpm = NumberOr(Sub(engineResults, "PeakBoostRPM"), 0)
		local charger, chargerWhy = "natural", "no forced induction"
		local aspiration = "none fitted"
		local engineModelInfo = Sub(Sub(trim, "EngineInfo"), "ModelInfo")
		local blower = nil
		local capacity = NumberOr(Sub(engineModelInfo, "Capacity"), 0)

		--WHAT THE CHARGER ACTUALLY IS, measured rather than assumed. Automation models these
		--properly and none of it was being read, so the sound was working from guesses where
		--it could have been working from numbers:
		--
		--  SuperchargerRPMMax  the blower's own shaft speed at the engine's max rpm. The
		--                      whine is the lobes passing, so this IS its pitch - it replaces
		--                      an assumed 2:1 pulley, which on this car should have been
		--                      1.71:1, leaving the note about 17% sharp.
		--  StressSurge         how close the compressor runs to SURGE, which is the flutter
		--                      you hear when a turbo is pushed against a closed throttle.
		--  MaxPressureRatio    with the wheel diameter, this gives compressor tip speed and
		--                      so shaft speed, which is what sets a turbo's whistle.
		--  BearingType         a ball-bearing turbo spools noticeably faster than a journal
		--                      one, which is lag rather than sound.
		--  IsVGT               variable geometry: no meaningful lag at all.
		--  Turbo_2.IsValid     a second turbo. Two smaller ones do not sound like one big one.
		local facts = ChargerFacts(engineModelInfo)

		if peakBoost > 0.01 then
			--DERIVED HERE, not borrowed. This read a variable named `engineModel`, which is a
			--local belonging to a different function four thousand lines up the file - so in
			--this scope it was a global that had never been assigned, and every lookup
			--through it returned nil. Lua raises nothing for that; the charger simply came
			--back unnamed and the fallback called it a turbo.
			--
			--The giveaway was one export disagreeing with itself: engine.ini got the
			--supercharger's LAG_UP=0.95 while engine_sound.ini said "unrecognised", from the
			--same function on the same car.
			local kind, why, named, which = ChargerKind(engineModelInfo)
			aspiration = named
			blower = which

			if kind then
				charger, chargerWhy = kind, why
			else
				--A CHARGER WE CANNOT NAME. Turbo is the safer guess: it is much the more
				--common of the two, and a turbo layer on a supercharged car is wrong only in
				--its timing while a supercharger layer on a turbo car is wrong constantly.
				charger = "turbo"
				chargerWhy = why .. ", assuming turbo"
			end
		end

		Data["AC_Aspiration"] = string.format("%s - %s", charger, chargerWhy)

		Files["extension/engine_sound.ini"] = JoinLines({
			"; Generated by the Automation Assetto Corsa exporter " .. EXPORTER_VERSION .. ", for acTweaker's engine",
			"; sound job. Delete it and the sound falls back to a neutral 0.40.",
			";",
			"; This is a VOLUME and not a filter. CSP's loose-file audio events expose only a",
			"; per-camera multiplier, so a quieter cabin is the only muffling available to",
			"; them - vanilla AC does it properly with a second, filtered recording inside an",
			"; FMOD bank, which a generated car has no way to produce.",
			"",
			--WHAT KIND OF MACHINE THIS IS, stated before anything describing an engine. An
			--electric car has no bore, no cylinders and no exhaust, so every figure below is
			--about parts it does not have - and acTweaker's engine-sim route cannot make its
			--noise at all, because engine-sim simulates combustion. It has to synthesise a
			--motor instead, and this is the line that tells it to.
			"[MOTOR]",
			CarIsElectric(CarCalculator) and "TYPE=electric" or "TYPE=combustion",
			"",
			"[INTERIOR]",
			string.format("; %s", why),
			string.format("VOLUME=%.2f", volume),
			string.format("; interior: %s", interior),
			string.format("; convertible: %.2f", open),
			"",
			"[EXTERIOR]",
			string.format("; %s", exteriorWhy),
			string.format("VOLUME=%.2f", exterior),
			string.format("; noise: %.2f of %.2f", noise, maxNoise),
			"",
			"[ASPIRATION]",
			string.format("; %s", chargerWhy),
			string.format("TYPE=%s", charger),
			string.format("PEAK_BOOST=%.3f", peakBoost),
			string.format("PEAK_BOOST_RPM=%.0f", boostRpm),
			--HOW BIG THE CHARGER IS, which decides how much of a noise it makes. A big turbo
			--on a large engine is a different sound from a small one on an economy car, and
			--until this was read the two were identical.
			--
			--THE UNIT DEPENDS ON THE TYPE, so it cannot be compared across them directly: a
			--2.0 L turbo reads 64.2, which is compressor-wheel millimetres, while a 7.4 L
			--Roots reads 3.92, which is litres swept per revolution. Written raw, with the
			--engine's capacity beside it, so whatever consumes it can normalise for itself.
			string.format("CHARGER_SIZE=%.3f", facts.size),
			--WHICH KIND OF BLOWER. Roots, twin-screw and centrifugal are three different
			--noises, and only the first was ever made.
			string.format("SUPERCHARGER=%s", tostring(blower or "none")),
			"; measured, not assumed - see the note in the exporter",
			string.format("CHARGER_RPM_MAX=%.0f", facts.chargerRpm),
			string.format("ENGINE_RPM_MAX=%.0f", facts.engineRpm),
			string.format("PRESSURE_RATIO=%.3f", facts.ratio),
			string.format("COMPRESSOR_TRIM=%.2f", facts.trim),
			string.format("SURGE=%.4f", facts.surge),
			string.format("BEARING=%s", facts.bearing),
			string.format("VGT=%s", facts.vgt and "1" or "0"),
			string.format("TURBO_COUNT=%.0f", facts.turbos),
			string.format("TURBO_SETUP=%s", facts.setupName),
			string.format("ENGINE_CAPACITY=%.3f", capacity),
			string.format("; automation calls it: %s", aspiration)
		})

		Data["AC_InteriorSound"] = string.format("%.2f - %s", volume, why)
	end

	--THE ENGINE AS AN ENGINE-SIM SCRIPT, written beside the car so the sound can be made from
	--the real engine rather than a borrowed one. It is an input to a separate tool, not audio,
	--so nothing here depends on it and a failure is reported rather than fatal.
	local engineSim, engineSimNote = SafeCall(CACExporter.BuildEngineSimFile, CarCalculator)

	if type(engineSim) == "string" then
		Files["engine-sim/engine.mr"] = engineSim
		Data["AC_EngineSim"] = tostring(engineSimNote)
	else
		Data["AC_EngineSim"] = "not written: " .. tostring(engineSimNote)
	end

	--WHAT THE ENGINE IS, for the DLL to pick a sound bank with.
	--
	--AC needs an FMOD bank and one cannot be synthesised, so the exporter borrows one from a
	--car the user already owns. What decides which is CYLINDER COUNT first, then aspiration,
	--with capacity only as a fallback - a turbocharged one-litre four and a naturally
	--aspirated one-litre triple sound nothing alike, and capacity alone cannot tell them
	--apart.
	--
	--A note here used to claim aspiration was out of reach without the SDK's dataset
	--resource. IT WAS NEVER OUT OF REACH: PeakBoost is read a few hundred lines above this
	--to tag the car as turbocharged in ui_car.json, and it is the same number.
	do
		local TrimInfo = Sub(Sub(CarCalculator, "CarInfo"), "TrimInfo")
		local EngineInfo = Sub(TrimInfo, "EngineInfo")
		local ModelInfo = Sub(EngineInfo, "ModelInfo")
		local PlatformInfo = Sub(EngineInfo, "PlatformInfo")
		local EngineResults = Sub(ModelInfo, "Results")

		local litres = NumberOr(Sub(Sub(TrimInfo, "Results"), "Capacity"), 0)

		Data["AC_EngineLitres"] = string.format("%.4f", litres)

		--A borrowed bank has no sound authored above its own top note, so this is the figure
		--the donor actually has to cover - everything else only shortlists.
		local limiter = NumberOr(Sub(EngineResults, "MaxRPM"), 0)

		Data["AC_EngineRPMLimit"] = string.format("%.0f", limiter)

		--Aspiration. The same test the ui_car tag uses.
		local peakBoost = NumberOr(Sub(EngineResults, "PeakBoost"), 0)

		Data["AC_EngineTurbo"] = peakBoost > 0.01 and "1" or "0"

		--CYLINDER COUNT. THE FIELD NAME IS KNOWN NOW: EngineInfo.PlatformInfo.BlockConfig
		--.Cylinders.
		--
		--This was a SEARCH - every key of two tables walked looking for one that mentioned a
		--cylinder and held a number between 1 and 16 - adopted because the name genuinely was
		--not known. The only reason it was not known is that the api dump this exporter writes
		--expands CarInfo and stops at EngineInfo, so nothing ever looked inside. It is read
		--directly now, and the dump reaches in as well so the blind spot does not come back.
		--
		--THE SEARCH IS KEPT BENEATH IT rather than deleted. It is the fallback if the field is
		--ever renamed or missing, and it costs nothing while the direct read succeeds - the
		--hunt returns immediately once cylinders is non-zero. The report says which answered,
		--so a silent fall back to the old behaviour is still visible.
		local cylinders, foundIn = 0, "not found"

		local direct = Sub(Sub(PlatformInfo, "BlockConfig"), "Cylinders")

		if IsNumber(direct) and direct >= 1 and direct <= 16 then
			cylinders = direct
			foundIn = "PlatformInfo.BlockConfig.Cylinders"
		end

		--NO pcall. It is not in Automation's sandbox - line 8 of this file says so, and using
		--it here took the whole export down with "attempt to call global 'pcall' (a nil
		--value)". pairs IS available and is used elsewhere in this file, so the walk itself is
		--fine; it just cannot be wrapped in a net. Everything below is guarded by type checks
		--instead, because an error here has nothing to catch it.
		local function hunt(tbl, label)
			if cylinders > 0 or type(tbl) ~= "table" or type(pairs) ~= "function" then
				return
			end

			--Bounded. These are engine-side tables handed over by the game rather than
			--anything this exporter built, and a runaway walk would hang the export with no
			--way to interrupt it
			local looked = 0

			for key, value in pairs(tbl) do
				looked = looked + 1

				if type(key) == "string" and type(value) == "number"
					and string.find(string.lower(key), "cylinder")
					and value >= 1 and value <= 16 then
					cylinders = value
					foundIn = label .. "." .. key
					return
				end

				if looked > 400 then
					foundIn = "gave up walking " .. label .. " after 400 keys"
					return
				end
			end
		end

		hunt(EngineResults, "Results")
		hunt(ModelInfo, "ModelInfo")

		Data["AC_EngineCylinders"] = string.format("%d", cylinders)
		Data["AC_EngineCylindersFrom"] = foundIn
	end

	Data["__SuccessfulLuaExport__"] = "true"

	return Files, Data
end
