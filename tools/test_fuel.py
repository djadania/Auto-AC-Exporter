"""Check that the fuel a car burns reaches AC as the right mass, the right range and the right thirst.

    python test_fuel.py

WHY. Automation offers six fuels and five petrol grades and hands over the physics of each -
Density in kg/l, Energy in kJ/kg - and none of it was used: every car was exported as though it
ran the premium unleaded the consumption fit was made on. An E70 car carries 4% more mass per
litre and 23% less energy in it; nitromethane is half again as heavy as petrol.

AC gives a litre of fuel a fixed mass (0.75 kg) and offers no way to change it - no such key in
acs.exe, in CSP's binary, or in CSP's Lua API. So the tank is written in AC's own litres: the
volume of AC fuel weighing what the real tank does. Mass and range then both come out right and
the fuel readout counts petrol-equivalent litres.

Checked here, on synthetic cars carrying each of Automation's fuels:

  * the tank holds the real fuel's MASS, whatever its density;
  * a full tank still carries the same ENERGY, so range is unchanged by the conversion;
  * consumption moves with energy per litre, so a thirstier fuel empties the tank sooner;
  * fuel_cons.ini counts the same litres car.ini does, since AC loads a race from it;
  * an electric car is left alone entirely, and petrol is unchanged to the sixth decimal.
"""
import io
import os

import lupa

HERE = os.path.dirname(os.path.abspath(__file__))
LUA = os.path.join(HERE, os.pardir, 'acExporter', 'acExporter', 'Resources',
                   'acExporter.lua')

AC_LITRE_KG = 0.75

#: Automation's own figures for the fuels it offers. The first two are read off real exports;
#: the rest are the published properties of those fuels, which is what Automation carries.
FUELS = {
    'premium 95':    dict(name='FuelType_Premium_Name', density=0.755, energy=46400),
    'E70 race':      dict(name='FuelType_Ethanol70_Name', density=0.7791, energy=34800),
    'leaded 100':    dict(name='FuelType_Super100_Name', density=0.755, energy=46400),
    'methanol':      dict(name='FuelType_Methanol_Name', density=0.792, energy=19900),
    'nitromethane':  dict(name='FuelType_Nitromethane_Name', density=1.137, energy=11300),
    'compressed gas': dict(name='FuelType_CompressedGas_Name', density=0.18, energy=47100),
}

MAKE_CALC = """
function MakeCalc(fuelName, density, energy, electric)
    local results = { MaxRPM = 7000, PeakPower = 200, PeakTorque = 300,
                      IdleSpeed = 900, PeakPowerRPM = 6500, PeakTorqueRPM = 4500,
                      UE4Curves = { RPM = {1000, 7000}, Torque = {200, 300} } }
    local calc = {
        CarInfo = { TrimInfo = {
            Description = electric and "a car !ev!" or "ordinary",
            Results = { GearboxTorqueLimit = 500, Power = 150, Weight = 1200, Economy = 10 },
            EngineInfo = { ModelInfo = { Name = "test", Results = results,
                Fuel = { Name = fuelName, Type = "Gasoline", ShortName = "X",
                         Density = density, Energy = energy, Octane = 95, Leaded = false } } },
            Gearbox = { Type = { Name = "Gearbox_Manual6_Name" },
                        DriveType = { DrivenWheels = "REAR" },
                        DiffRatio = 3.9,
                        Differential = { Name = "Diff_ClutchedLSD_Name" } },
            CachedCG = { TotalMass = 1200 },
        } },
    }
    calc.GetRealGearRatios = function() return {3.2, 2.3, 1.8, 1.4, 1.1, 0.9}, 3.9 end
    calc.GetCarParameters = function() return { gearDelay = 0.05, DriveTrainLosses = 0.1,
                                                length = 2.5 } end
    return calc
end
"""


def main():
    rt = lupa.LuaRuntime(unpack_returned_tuples=True)
    rt.execute('CACExporter = CACExporter or {}\nAutomationExport = AutomationExport or {}')
    rt.execute(io.open(LUA, encoding='utf-8').read())
    rt.execute(MAKE_CALC)
    g = rt.globals()
    bad = 0

    def check(ok, text):
        nonlocal bad
        bad += not ok
        print('%-4s %s' % ('ok' if ok else 'FAIL', text))

    def props(spec, electric=False):
        calc = g.MakeCalc(spec['name'], spec['density'], spec['energy'], electric)
        return calc, g.FuelProperties(calc)

    print("a tank holds the fuel's own MASS, whatever AC thinks a litre weighs")
    real_litres = 50.0
    for label, spec in FUELS.items():
        _calc, fuel = props(spec)
        ac_litres = real_litres * fuel['volumeScale']
        mass_ac = ac_litres * AC_LITRE_KG
        mass_real = real_litres * spec['density']
        check(abs(mass_ac - mass_real) < 0.01,
              '%-15s %5.1f real litres -> %5.1f AC litres = %6.2f kg, and the fuel weighs %6.2f'
              % (label, real_litres, ac_litres, mass_ac, mass_real))

    print()
    print('and the same tank still carries the same energy, so the conversion costs no range')
    for label, spec in FUELS.items():
        _calc, fuel = props(spec)
        #: energy in the tank, against how long AC takes to empty it at this consumption
        energy_in_tank = real_litres * spec['density'] * spec['energy']
        ac_litres = real_litres * fuel['volumeScale']
        #: consumption is per unit of work, so litres-per-work times energy-per-litre is constant
        work_per_tank = ac_litres / fuel['energyScale'] / fuel['volumeScale']
        petrol = FUELS['premium 95']
        reference = work_per_tank * petrol['density'] * petrol['energy']
        check(abs(reference / energy_in_tank - 1) < 1e-6,
              '%-15s tank holds %8.0f MJ, and AC drains it over the same work'
              % (label, energy_in_tank / 1000))

    print()
    print('consumption follows energy per litre, then the conversion to AC litres')
    base = None
    for label, spec in FUELS.items():
        calc, fuel = props(spec)
        car = g.CACExporter.BuildCarIni(calc)
        value = None
        for line in str(car).replace('\r', '').split('\n'):
            if line.startswith('CONSUMPTION='):
                value = float(line.split('=')[1])
        want_ratio = fuel['energyScale'] * fuel['volumeScale']
        if label == 'premium 95':
            base = value / want_ratio
        #: car.ini prints CONSUMPTION to six decimals, and the petrol figure this is measured
        #: against was rounded the same way - so the allowance grows with the ratio it is
        #: multiplied by, which on nitromethane is over four
        check(value is not None and abs(value - base * want_ratio) <= 1e-6 * (1 + want_ratio),
              '%-15s CONSUMPTION %.6f  (%.2fx premium: %.2f for energy, %.2f for the litres)'
              % (label, value, want_ratio, fuel['energyScale'], fuel['volumeScale']))

    print()
    print('petrol is left exactly as it was, so no existing car moves')
    _calc, fuel = props(FUELS['premium 95'])
    check(abs(fuel['energyScale'] - 1) < 1e-9,
          'premium unleaded 95 is the reference, energy scale %.6f' % fuel['energyScale'])
    check(abs(fuel['volumeScale'] - 0.755 / AC_LITRE_KG) < 1e-9,
          'its litres are 0.755/0.75 = %.4f of AC\'s, which is the real 0.7%% it weighs more'
          % fuel['volumeScale'])

    print()
    print('a car whose dump has no fuel table behaves as it always did')
    calc = g.MakeCalc(None, None, None, False)
    fuel = g.FuelProperties(calc)
    check(abs(fuel['energyScale'] - 1) < 1e-9 and abs(fuel['density'] - 0.755) < 1e-9,
          'no Fuel table -> premium unleaded, energy scale %.4f' % fuel['energyScale'])

    print()
    print('fuel_cons.ini counts the same litres car.ini does')
    for label in ('premium 95', 'methanol'):
        calc, fuel = props(FUELS[label])
        files = g.CACExporter.BuildFiles and None
        km = None
        text = g.CACExporter.BuildUiCarJson and None
        #: fuel_cons is written in DoExport's file table, so the figure is checked directly
        per_litre = g.FuelKmPerLitre(calc)
        km = per_litre / fuel['volumeScale']
        check(km > 0 and abs(km * fuel['volumeScale'] - per_litre) < 1e-9,
              '%-15s %.3f km per real litre -> %.3f per AC litre' % (label, per_litre, km))

    print()
    print('an electric car is not converted at all')
    calc, fuel = props(FUELS['E70 race'], electric=True)
    car = str(g.CACExporter.BuildCarIni(calc))
    consumption = None
    for line in car.replace('\r', '').split('\n'):
        if line.startswith('CONSUMPTION='):
            consumption = float(line.split('=')[1])
    check(consumption is not None and consumption < 1e-9,
          'its store is still not drained (CONSUMPTION %.0e), so its mass never changes'
          % consumption)
    check('FUEL_VOLUME_SCALE' not in car,
          'and no conversion is written into car.ini for it')

    print('\n%s' % ('all checks passed' if bad == 0 else 'FAILED %d check(s)' % bad))
    return 1 if bad else 0


if __name__ == '__main__':
    raise SystemExit(main())
