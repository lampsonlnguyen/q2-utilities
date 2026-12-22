/* SPDX-License-Identifier: GPL-3.0-only
 * The converter's units, each as so many of its category's own unit; the first two are what a category opens on.
 * A factor is written from its definition where it has one, so it can be checked by reading. */
#ifndef UTILITIES_CONVERTER_UNITS_H
#define UTILITIES_CONVERTER_UNITS_H

typedef struct { const char *name; double scale, offset; } Unit;

#define INCH .0254
#define FOOT (12 * INCH)
#define MILE (5280 * FOOT)
#define POUND .45359237
#define GRAVITY 9.80665
#define POUND_FORCE (POUND * GRAVITY)
#define GALLON (231 * INCH * INCH * INCH * 1000) /* US, in liters */
#define IMPERIAL 4.54609
#define BTU 1055.05585262
#define DAY 86400.0
#define YEAR (365.2425 * DAY)
#define PI 3.14159265358979323846

static const Unit length[] = { /* meters */
    {"Kilometers", 1000, 0}, {"Miles", MILE, 0}, {"Meters", 1, 0}, {"Feet", FOOT, 0}, {"Centimeters", .01, 0},
    {"Inches", INCH, 0}, {"Millimeters", .001, 0}, {"Yards", 3 * FOOT, 0}, {"Nautical Miles", 1852, 0},
    {"Micrometers", 1e-6, 0}, {"Nanometers", 1e-9, 0}, {"Mils", INCH / 1000, 0}, {"Points", INCH / 72, 0},
    {"Fathoms", 6 * FOOT, 0}, {"Furlongs", 660 * FOOT, 0}, {"Astronomical Units", 149597870700.0, 0},
    {"Light-Years", 9460730472580800.0, 0}, {"Parsecs", 149597870700.0 * 648000 / PI, 0} };
static const Unit mass[] = { /* kilograms */
    {"Kilograms", 1, 0}, {"Pounds", POUND, 0}, {"Grams", .001, 0}, {"Ounces", POUND / 16, 0}, {"Milligrams", 1e-6, 0},
    {"Micrograms", 1e-9, 0}, {"Metric Tons", 1000, 0}, {"US Tons", 2000 * POUND, 0}, {"UK Tons", 2240 * POUND, 0},
    {"Stones", 14 * POUND, 0}, {"Carats", 2e-4, 0}, {"Grains", POUND / 7000, 0}, {"Troy Ounces", 480 * POUND / 7000, 0} };
static const Unit temperature[] = { /* kelvins above absolute zero */
    {"Celsius", 1, 273.15}, {"Fahrenheit", 5.0 / 9, 273.15 - 32 * 5.0 / 9}, {"Kelvin", 1, 0}, {"Rankine", 5.0 / 9, 0} };
static const Unit area[] = { /* square meters */
    {"Square Meters", 1, 0}, {"Square Feet", FOOT * FOOT, 0}, {"Square Kilometers", 1e6, 0}, {"Square Miles", MILE * MILE, 0},
    {"Hectares", 1e4, 0}, {"Acres", 43560 * FOOT * FOOT, 0}, {"Square Yards", 9 * FOOT * FOOT, 0},
    {"Square Centimeters", 1e-4, 0}, {"Square Inches", INCH * INCH, 0}, {"Square Millimeters", 1e-6, 0} };
static const Unit volume[] = { /* liters */
    {"Liters", 1, 0}, {"US Gallons", GALLON, 0}, {"Milliliters", .001, 0}, {"US Fluid Ounces", GALLON / 128, 0},
    {"US Cups", GALLON / 16, 0}, {"US Pints", GALLON / 8, 0}, {"US Quarts", GALLON / 4, 0},
    {"US Tablespoons", GALLON / 256, 0}, {"US Teaspoons", GALLON / 768, 0}, {"Metric Cups", .25, 0},
    {"UK Gallons", IMPERIAL, 0}, {"UK Quarts", IMPERIAL / 4, 0}, {"UK Pints", IMPERIAL / 8, 0},
    {"UK Fluid Ounces", IMPERIAL / 160, 0}, {"Cubic Meters", 1000, 0}, {"Cubic Centimeters", .001, 0},
    {"Cubic Feet", 1728 * GALLON / 231, 0}, {"Cubic Inches", GALLON / 231, 0}, {"Cubic Yards", 46656 * GALLON / 231, 0},
    {"Oil Barrels", 42 * GALLON, 0} };
static const Unit speed[] = { /* meters a second */
    {"Kilometers/Hour", 1 / 3.6, 0}, {"Miles/Hour", MILE / 3600, 0}, {"Meters/Second", 1, 0}, {"Feet/Second", FOOT, 0},
    {"Knots", 1852.0 / 3600, 0}, {"Centimeters/Second", .01, 0}, {"Speed of Light", 299792458, 0} };
static const Unit time_units[] = { /* seconds */
    {"Hours", 3600, 0}, {"Minutes", 60, 0}, {"Seconds", 1, 0}, {"Milliseconds", .001, 0}, {"Microseconds", 1e-6, 0},
    {"Nanoseconds", 1e-9, 0}, {"Days", DAY, 0}, {"Weeks", 7 * DAY, 0}, {"Average Months", YEAR / 12, 0},
    {"Average Years", YEAR, 0}, {"Decades", 10 * YEAR, 0}, {"Centuries", 100 * YEAR, 0} };
static const Unit data[] = { /* bytes */
    {"Megabytes", 1e6, 0}, {"Mebibytes", 1048576, 0}, {"Bits", .125, 0}, {"Bytes", 1, 0}, {"Kilobits", 125, 0},
    {"Kilobytes", 1e3, 0}, {"Kibibytes", 1024, 0}, {"Megabits", 125e3, 0}, {"Gigabits", 125e6, 0}, {"Gigabytes", 1e9, 0},
    {"Gibibytes", 1073741824, 0}, {"Terabytes", 1e12, 0}, {"Tebibytes", 1099511627776.0, 0}, {"Petabytes", 1e15, 0},
    {"Pebibytes", 1125899906842624.0, 0} };
static const Unit data_rate[] = { /* bits a second */
    {"Megabits/Second", 1e6, 0}, {"Megabytes/Second", 8e6, 0}, {"Bits/Second", 1, 0}, {"Kilobits/Second", 1e3, 0},
    {"Kilobytes/Second", 8e3, 0}, {"Mebibytes/Second", 8388608, 0}, {"Gigabits/Second", 1e9, 0}, {"Gigabytes/Second", 8e9, 0} };
static const Unit pressure[] = { /* pascals */
    {"Bar", 1e5, 0}, {"Pounds/Sq Inch", POUND_FORCE / (INCH * INCH), 0}, {"Pascals", 1, 0}, {"Hectopascals", 100, 0},
    {"Kilopascals", 1e3, 0}, {"Megapascals", 1e6, 0}, {"Millibars", 100, 0}, {"Atmospheres", 101325, 0},
    {"Torr", 101325.0 / 760, 0}, {"mm of Mercury", 133.322387415, 0}, {"Inches of Mercury", 25.4 * 133.322387415, 0},
    {"Inches of Water", INCH * 1000 * GRAVITY, 0} };
static const Unit energy[] = { /* joules */
    {"Kilojoules", 1e3, 0}, {"Kilocalories", 4184, 0}, {"Joules", 1, 0}, {"Calories", 4.184, 0}, {"Megajoules", 1e6, 0},
    {"Watt-Hours", 3600, 0}, {"Kilowatt-Hours", 3.6e6, 0}, {"BTU", BTU, 0}, {"US Therms", 105480400, 0},
    {"Foot-Pounds", FOOT * POUND_FORCE, 0}, {"Electronvolts", 1.602176634e-19, 0} };
static const Unit power[] = { /* watts */
    {"Kilowatts", 1e3, 0}, {"Horsepower", 550 * FOOT * POUND_FORCE, 0}, {"Watts", 1, 0}, {"Milliwatts", .001, 0},
    {"Megawatts", 1e6, 0}, {"Metric Horsepower", 75 * GRAVITY, 0}, {"BTU/Hour", BTU / 3600, 0},
    {"Foot-Pounds/Second", FOOT * POUND_FORCE, 0}, {"Cooling Tons", 12000 * BTU / 3600, 0} };
static const Unit force[] = { /* newtons */
    {"Newtons", 1, 0}, {"Pounds-Force", POUND_FORCE, 0}, {"Kilonewtons", 1e3, 0}, {"Kilograms-Force", GRAVITY, 0},
    {"Grams-Force", GRAVITY / 1000, 0}, {"Ounces-Force", POUND_FORCE / 16, 0}, {"Kips", 1000 * POUND_FORCE, 0}, {"Dynes", 1e-5, 0} };
static const Unit torque[] = { /* newton-meters */
    {"Newton-Meters", 1, 0}, {"Pound-Feet", FOOT * POUND_FORCE, 0}, {"Pound-Inches", INCH * POUND_FORCE, 0},
    {"Ounce-Inches", INCH * POUND_FORCE / 16, 0}, {"Kilogram-Meters", GRAVITY, 0}, {"Kilogram-Centimeters", GRAVITY / 100, 0} };
static const Unit angle[] = { /* degrees */
    {"Degrees", 1, 0}, {"Radians", 180 / PI, 0}, {"Milliradians", .18 / PI, 0}, {"Gradians", .9, 0},
    {"Arcminutes", 1.0 / 60, 0}, {"Arcseconds", 1.0 / 3600, 0}, {"Turns", 360, 0} };
static const Unit frequency[] = { /* hertz */
    {"Hertz", 1, 0}, {"Turns/Minute (RPM)", 1.0 / 60, 0}, {"Beats/Minute (BPM)", 1.0 / 60, 0}, {"Kilohertz", 1e3, 0},
    {"Megahertz", 1e6, 0}, {"Gigahertz", 1e9, 0}, {"Radians/Second", 1 / (2 * PI), 0} };
static const Unit fuel[] = { /* kilometers a liter; a scale below zero is how much a fixed way takes instead */
    {"US Miles/Gallon", MILE / 1000 / GALLON, 0}, {"Liters/100 km", -100, 0}, {"UK Miles/Gallon", MILE / 1000 / IMPERIAL, 0},
    {"Kilometers/Liter", 1, 0} };
static const Unit density[] = { /* kilograms a cubic meter */
    {"Kilograms/Cubic m", 1, 0}, {"Pounds/Cubic Foot", POUND / (FOOT * FOOT * FOOT), 0}, {"Grams/Cubic cm", 1e3, 0},
    {"Pounds/Cubic Inch", POUND / (INCH * INCH * INCH), 0}, {"Pounds/US Gallon", POUND * 1000 / GALLON, 0} };
static const Unit flow[] = { /* liters a minute */
    {"Liters/Minute", 1, 0}, {"US Gallons/Minute", GALLON, 0}, {"Liters/Second", 60, 0}, {"Milliliters/Minute", .001, 0},
    {"Cubic Meters/Hour", 1000.0 / 60, 0}, {"Cubic Feet/Minute", 1728 * GALLON / 231, 0} };
static const Unit acceleration[] = { /* meters a second squared */
    {"Meters/Second Sq", 1, 0}, {"Standard Gravity", GRAVITY, 0}, {"Feet/Second Sq", FOOT, 0}, {"Gals", .01, 0} };
static const Unit charge[] = { /* coulombs */
    {"Milliamp-Hours", 3.6, 0}, {"Coulombs", 1, 0}, {"Amp-Hours", 3600, 0} };
static const Unit light[] = { /* lux */
    {"Lux", 1, 0}, {"Foot-Candles", 1 / (FOOT * FOOT), 0}, {"Phots", 1e4, 0} };
static const Unit brightness[] = { /* candelas a square meter */
    {"Nits", 1, 0}, {"Foot-Lamberts", 1 / (PI * FOOT * FOOT), 0}, {"Lamberts", 1e4 / PI, 0} };
static const Unit magnetic[] = { /* teslas */
    {"Teslas", 1, 0}, {"Gauss", 1e-4, 0}, {"Milliteslas", 1e-3, 0}, {"Microteslas", 1e-6, 0} };
static const Unit radiation[] = { /* sieverts */
    {"Millisieverts", 1e-3, 0}, {"Millirem", 1e-5, 0}, {"Sieverts", 1, 0}, {"Microsieverts", 1e-6, 0}, {"Rem", .01, 0} };

#define CATEGORY(name, units) {name, units, (int)(sizeof units / sizeof units[0])}
static const struct { const char *name; const Unit *units; int count; } categories[] = {
    CATEGORY("Length", length), CATEGORY("Mass", mass), CATEGORY("Temperature", temperature), CATEGORY("Volume", volume),
    CATEGORY("Area", area), CATEGORY("Speed", speed), CATEGORY("Time", time_units), CATEGORY("Data", data),
    CATEGORY("Data Rate", data_rate), CATEGORY("Energy", energy), CATEGORY("Power", power), CATEGORY("Pressure", pressure),
    CATEGORY("Force", force), CATEGORY("Torque", torque), CATEGORY("Fuel Economy", fuel), CATEGORY("Angle", angle),
    CATEGORY("Frequency", frequency), CATEGORY("Flow", flow), CATEGORY("Density", density),
    CATEGORY("Acceleration", acceleration), CATEGORY("Electric Charge", charge), CATEGORY("Light", light),
    CATEGORY("Brightness", brightness), CATEGORY("Magnetic Field", magnetic), CATEGORY("Radiation Dose", radiation) };
#undef CATEGORY
#define CATEGORY_COUNT ((int)(sizeof categories / sizeof categories[0]))
#endif
