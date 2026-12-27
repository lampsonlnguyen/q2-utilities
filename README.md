# Utilities

A native Library card app with full-screen tools for the Shanling Q2 running [Q2 Pod](https://github.com/DiamondBond/q2-pod).

[Download the latest release](https://github.com/lampsonlnguyen/q2-utilities/releases/latest) · [Build status](https://github.com/lampsonlnguyen/q2-utilities/actions)

Open **Library → Utilities** to access the following tools.

| Tool | Features |
| --- | --- |
| Stopwatch | Start, pause, resume, and reset. Shows elapsed time to hundredths of a second and the latest four lap splits. A running stopwatch keeps counting when you leave it, except in Standby. Time and laps stay in RAM until you reset the stopwatch or restart the Q2. |
| World Clock | Saved cities with local time, date, UTC offset, DST and day/night. Add time zones using the world map picker. |
| Calendar | Monthly calendar, Today shortcut, and optional Google Calendar connection, cached events and agenda. Google sync requires a configured calendar service and Vault. |
| To-Do List | Add, complete, reopen, and delete up to 32 tasks. Type names of up to 140 characters on the Q2's own T9 keypad (`, abc def Del / ghi jkl mno ABC / pqrs tuv wxyz 123 / .?! space Done Clear`): press a key again within 1.2 s to cycle its letters (the letters show above the keypad), ABC switches case, 123 types digits, and Done saves; a count above the keypad shows how many you have used, and long names end in "…" in the list and wrap in full on the task's page. Deleting a task asks first. If Q2 Pod closes the list while you type, the name waits until you open it again. Tasks are saved in `.utilities/tasks.tsv` on the SD card. "Not Saved" beside a task means that its last change was not kept, and beside New Task that the new one was not: the card is full or could not be written. "Not Loaded" in the title means that the list is damaged or could not be read: the file stays as it is, and nothing is saved until the tool is opened again and can read it. If it keeps saying so, correct or delete `tasks.tsv` with a computer; [World Clock](#world-clock) says where the folder is. |
| Calculator | Add, subtract, multiply, and divide with decimal input. Operations are evaluated in entry order. **AC** clears the calculator and **Del** erases the last digit. If Q2 Pod closes it, the sum waits until you open it again. |
| Metronome | Classic Wittner-style pyramid, swinging pendulum, 30–300 BPM, tap tempo, adjustable beats per bar, and toggleable audio clicks. |
| Timer | Set a countdown, start or pause, and cancel; supports a saved alarm ringtone. Without one it ends silently, and the page says so beforehand. A paused timer waits when you leave it, until the Q2 restarts. |
| Unit Converter | More than 200 units in 25 categories, offline: turn the wheel to the category and units, type on the keypad, and read the result as you type. |
| Currency Converter | More than 150 currencies at the day's rates, which it gets online and keeps for use offline. |
| Weather | Current conditions, seven-day forecasts, home and saved city, Celsius/Fahrenheit, offline cache and manual refresh. |
| Ringtone Editor | Browse music on the SD card, choose a clip, preview and save an alarm ringtone. |
| Pomodoro | Focus and break lengths, a ring that runs down, and a dot for each focus done. A running session continues if Q2 Pod closes the tool; it is kept in RAM, until the Q2 restarts. It makes no sound. |
| Date Calculator | The date a number of months, weeks and days from today, before or after, with its weekday. A month without that day gives its last one. |
| Binary Calculator | 16-bit whole numbers without a sign, in binary, decimal or hexadecimal, all shown at once. AND, OR, XOR, NOT, shifts by one, + − × ÷, in the order entered; what goes past 16 bits is dropped. |
| Engineering | Ohm's law (voltage and power from resistance and current), voltage divider, and ideal battery life. Resistors turn through the E24 values, the rest through two figures. |
| Event Counter | Four tally counters, saved in `.utilities/counters.tsv` on the SD card. Reset asks first. "Not Loaded" means that the file is damaged or could not be read: it stays as it is, and no count is saved until the tool is opened again and can read it. If it keeps saying so, delete `counters.tsv` with a computer to start again; [World Clock](#world-clock) says where the folder is. |
| Random Generator | A number between two ends (0 to 9999), one or two dice, or a coin with a count of both sides. A roll takes a third of a second; with Q2 Pod’s Reduce Motion the result is there at once. Not for passwords or cryptography. |

<!-- q2-readme-screenshots:start -->
## Screenshots

Actual app renderer output captured in the desktop host test environment.

<p align="center">
  <img src="docs/screenshots/menu.png" alt="Menu" width="240">
  <img src="docs/screenshots/stopwatch.png" alt="Stopwatch" width="240">
  <img src="docs/screenshots/calendar.png" alt="Calendar" width="240">
</p>

<p align="center">
  <img src="docs/screenshots/calculator.png" alt="Calculator" width="240">
  <img src="docs/screenshots/pomodoro.png" alt="Pomodoro" width="240">
  <img src="docs/screenshots/date-calculator.png" alt="Date Calculator" width="240">
</p>

<p align="center">
  <img src="docs/screenshots/binary-calculator.png" alt="Binary Calculator" width="240">
  <img src="docs/screenshots/unit-converter.png" alt="Unit Converter" width="240">
  <img src="docs/screenshots/currency-converter.png" alt="Currency Converter" width="240">
</p>

<p align="center">
  <img src="docs/screenshots/engineering.png" alt="Engineering" width="240">
  <img src="docs/screenshots/event-counter.png" alt="Event Counter" width="240">
  <img src="docs/screenshots/random-generator.png" alt="Random Generator" width="240">
</p>
<!-- q2-readme-screenshots:end -->

## Navigation and controls

The firmware draws the native Utilities menu. Selecting a tool opens its
full-screen interface or a native nested page (Weather and Ringtone Editor).
Turn the clickwheel to highlight an item, press Centre to select, or tap the
screen. Return goes back; holding Return is handled by Q2 Pod.

The full-screen tools follow the Q2 theme and wheel sensitivity. In Pomodoro,
Metronome, Date Calculator, Engineering and Random Generator, a value on a card
is changed as in Timer: press Centre on it, turn the wheel, and press Centre
again. A finger can also drag it up or down. Values with a long way to go speed
up when the wheel is turned fast. A running metronome keeps its beat while you
change the tempo this way.

Timer and metronome features use device timing rather than frame counting.
Physical audio output and behavior during firmware idle/termination depend on
the firmware and device configuration.

Music plays on while a tool is open, and Play/Pause and the side buttons control
it. Metronome takes the sound while it is in use; then songs play on from where
they were (radio and streaming apps stay stopped). Q2 Pod closes a tool two
minutes after its last input, unless Smart Awake is on. A running stopwatch,
timer, Pomodoro session or metronome keeps its tool open (Q2 Pod 1.9.6 or later).

To save battery, the screen dims while Stopwatch, Timer or Pomodoro runs and
nothing was pressed for 30 seconds. A touch only brightens it again. A key or
the wheel brightens it and works as always, so Centre still stops the stopwatch
at once. It also brightens when the time is up or the next Pomodoro part begins.

A press or a new page comes in over five of the screen's 60 pictures a second, a
step of the wheel over three. With Q2 Pod's Reduce Motion both are there at once.

## World Clock

World Clock displays saved cities and provides a world map picker to add time zones. Rows show local time, date, UTC offset and a sun or a moon. Times follow the Q2's 12- or 24-hour setting; day means 06:00–18:00 local. `+1 Day` / `-1 Day` indicates a date difference from the Q2's local date. "Not Saved" in the title means that the last city was not added or removed: the list has 64 already, or the card could not be written. "Not Loaded" there means that the saved cities could not be read: they stay as they are, and none can be added or removed until the tool is opened again and can read them. If it keeps saying so, delete `tasks.tsv.clocks` in the app's folder on the SD card with a computer to start again. That folder is `.q2/apps/utilities/`, or `.utilities/` on older versions of Q2 Pod.

Time zones use an embedded IANA-derived table, generated by `tools/gen_worldclock.py`, so the player does not require a system timezone database. Host tests cover daylight-saving transitions and date rollovers.

To take a city off the list, open it and choose **Remove Saved City**. It asks first.

Turn the clickwheel to move the highlight and press Centre to select. Utilities uses the **Wheel Sensitivity** from Q2 Pod’s **System settings → Controls** menu. You can also tap a button. Press Return to go back, or press it from the Utilities menu to exit. Returning from a city's detail view lands back on that city in the list. Q2 Pod also handles holding Return to close the app. Leaving the Calculator with Return clears it. Q2 Pod may close an idle card app after two minutes unless Smart Awake is enabled. What you typed or set in a calculator, a converter, Timer, Engineering, Metronome, Random Generator or on World Clock's map then waits until you open that tool again, and your selection in the Ringtone Editor until you open that song again.

### World map picker

The **Add Time Zone** row at the end of the World Clock list opens a
picker in the style of Ubuntu's Date & Time settings: a tiny world map
with a vertical line for every hour of longitude and a GMT scale below
it (-12 to +12), the pin city's band highlighted, and an info panel
underneath showing the city and country, its abbreviation and UTC
offset with the local time, and the date with its difference from Los
Angeles — the same tooltip Ubuntu shows over its map ("PDT (UTC-07),
Los Angeles, United States, 03:41").

Turn the wheel to move the pin from city to city, west to east, or tap
the map to jump to the nearest city (tapping the GMT scale picks by
longitude alone). Press Centre, or tap the info panel, to add that city
to the list, or to find it there; press Return to go back to the list
without adding one. The map is drawn from coarse continent outlines in
`src/app.c`, not from an image file: the map needs no external artwork, and
each city carries its latitude, longitude, country, and abbreviation
in `src/worldclock.c`. The Q2 is a colour screen, so each landmass gets
its own soft atlas colour (teal North America, green South America,
lavender Europe, sandy Africa, rose Asia, ochre Australia, and so on),
one fixed mid-tone palette that reads on both the light and the dark
paper, and the pin city's GMT band is tinted with the theme accent.

## Build and install

On Ubuntu or WSL, install the build tools and create a sysroot from the
original Shanling **Q2 Firmware V1.36 ZIP**.

```sh
sudo apt install clang lld make gcc binutils curl unzip squashfs-tools zip python3 python3-pil libasound2-dev libcurl4-openssl-dev
bash tools/mksysroot.sh "Q2 Firmware V1.36.zip" "$HOME/.cache/q2/sysroot"
make
```

Use the full path to the stock ZIP if it is outside the checkout. If you already
have a Q2 sysroot, run `make SYSROOT=/actual/sysroot/location`.

1. Install the latest release through the Q2 Pod App Store, or extract the release ZIP (or locally built `dist/.utilities.zip`) at the root of the SD card. Keep the complete `.utilities/` directory, including the Utilities, menu service and Weather executables, manifest, run script and assets. The leading dot may hide the folder in your file browser.
2. Eject the card and open **Library → Utilities**, above Games, in a Q2 Pod build containing [Library card-app placement](https://github.com/DiamondBond/q2-pod/commit/41b18ffa1979acaeeb98f49b7dd921d7d321b1ce).

The manifest uses `name=Utilities`, `row=library`, `audio=2`, `stop=1`, and `needs=vault`. Use a compatible Q2 Pod firmware with native card pages and screen rows, and the Vault dependency.

When upgrading from 2.1.8 or earlier, install the new card and launch it once before removing the old `.utilities-app/` directory. The launcher imports missing user files once, without overwriting existing data; the old directory remains as a backup. If Utilities says that it cannot copy your old data, free some space on the card and press Retry; keep `.utilities-app/` until then. Versions 2.1.9 to 2.2.0 left World Clock's cities behind. With the old directory still on the card, the next launch imports once more: your cities, unless you have added one since, and anything you have cleared since. Reboot before launching the new card and remove the old card after verifying your data to avoid duplicate menu entries. Google Calendar may require pairing again if Vault credentials are scoped to the old app ID.

For upgrades, overwrite the shipped files without deleting saved data in `.utilities/`. Reboot after installing so the RAM-copied service and Weather worker are replaced.

The store derives the app ID `utilities` from this repository name. The ZIP must contain `.utilities/q2app` and `.utilities/q2-utilities`; the native menu service, `.utilities/q2-utilities-menu`, runs from RAM and listens on `/tmp/q2-utilities.browse.sock`; full-screen tools use the input socket.

`make check` runs the host checks with a C compiler. It exercises the on-screen touch targets, wheel and Centre navigation, lap and pause timing, a leap-day calendar, to-do persistence, calculator error recovery, and World Clock navigation plus its DST transitions (US/EU spring-forward and fall-back, Sydney/Auckland reversed seasons, leap-day rollover, half-hour Mumbai) and the world map picker (longitude order, nearest-city taps including across the date line, Centre adding the city to the list, its detail view, Return back to the list).

`make fuzz` damages forecasts, city lists, exchange rates, calendars, saved settings and language files for a minute, in search of input that the app mishandles; `make fuzz FUZZ_SECONDS=600` goes on for longer. It needs `clang` and its sanitizers (`libclang-rt-18-dev` on Ubuntu 24.04).

## Credits

[Buddy](https://github.com/DiamondBond/q2-fidget) and [Groovebox](https://github.com/DiamondBond/q2-groovebox) by Diamond Bond are the reference implementations for the Q2 Pod manifest, framebuffer, and input socket. The Q2 startup code is adapted from the Rockbox startup file distributed by Groovebox (GPL-2.0-or-later). The faces in `src/font.h` are made by `tools/font.py` from Liberation Sans ([SIL Open Font License 1.1](tools/LiberationSans-OFL.txt)) and TeX Gyre Heros Bold ([GUST Font License](tools/GUST-FONT-LICENSE.txt)), the faces [Q2 Pod](https://github.com/DiamondBond/q2-pod/tree/main/assets/fonts) ships. The look in `src/look.c` — the ACCENTS tones from `patch/offsets.inc`, the card theme's rules from `patch/card_theme.c` and the flat palette from `patch/flat.c` — is ported from Q2 Pod.

## Appearance

Utilities follows Q2 Pod’s saved theme (Minimal, Modern, Classic or Classic Modern), its accent, Light Mode and Rounded Corners, and under Minimal and Modern the card theme, as the firmware reads them: `/mnt/data/config.ini` and `/mnt/data/q2pod-theme`, read when it opens, so reopen Utilities after changing your theme. Auto Light Mode uses the device’s local clock (light in the hours set in Q2 Pod, 07:00 to 19:00 unless changed) and updates while the app is open. Missing settings default to Minimal, Graphite, and dark mode.

Every screen is flat: the theme’s page and title bar with the title centred, its rows at its heights with its own chosen row, buttons and keys grey at rest, lit under the wheel and shaded under a finger; a page's main button has some of the accent always. Clocks follow the Q2’s time format. Deleting a task, removing a city and disconnecting Google Calendar ask first in Q2 Pod’s pop-up (`Q2_POPUP`). There is no on-screen back label: the wheel's Return key goes back. To-Do List and World Clock scroll with the wheel or a drag, and a drag turns the numbers of the other tools. Full-screen tool layouts are drawn directly; packaged launcher images are retained for firmware compatibility.

## Languages

Utilities shows the language Q2 Pod is set to (System settings → Language), in 33 languages besides English: menus, tools, units, currencies, dates and weather. Its translations are its own, in `lang/`, so it needs nothing else on the card. City names from a weather search, and most cities on the World Clock map, stay as the service gives them. Event titles, tasks and song names are drawn with the letters of English and of the texts in that language: any other letter loses its accent, or shows as "?". [lang/README.md](lang/README.md) says how to correct a translation.

## Automatic builds and releases

GitHub Actions tests and builds each push to `main` and every pull request. To try what is not released yet, download the **q2-utilities-card-app** artifact from a successful [run on `main`](https://github.com/lampsonlnguyen/q2-utilities/actions/workflows/build.yml?query=branch%3Amain). A pull request's run has one under the same name, with changes that nobody may have looked at yet. Or start a build with **Actions → q2-utilities → Run workflow**.

A new semantic version in `VERSION` on `main` triggers a release after host tests, MIPS compilation and ZIP validation pass. Pushing a version tag also builds and publishes a release, with the notes in `docs/releases/<tag>.md` if there are any; a tag with a suffix, such as `v2.4.0-beta.1`, becomes a pre-release, which Q2 Pod's App Store does not offer. A release published on GitHub's page gets its ZIP only when the build is over: until then, if it is marked Latest, the App Store can neither install nor update the app. The published asset is `q2-utilities-v<version>.zip`. Releases are stable by default.

CI downloads the official Shanling V1.36 ZIP from its published Google Drive link, verifies the SHA-256 in `tools/mksysroot.sh`, and caches the extracted build sysroot. Firmware files are not included in the release ZIP.

## Weather

Utilities incorporates the Q2 Weather engine directly, including current conditions, seven-day forecasts, manual and automatic home location, saved city, Celsius/Fahrenheit, offline cache, Open-Meteo/MET Norway and geolocation/geocoding fallbacks. Weather is a native card page. Weather uses text-only condition rows and the short `wx-` navigation namespace to stay within the firmware's 15-byte operation limit. The initial list is not automatically rebuilt while opening. Update Now and reopening the Weather page refresh its display. The ZIP contains a private Weather worker, started on demand by Utilities and isolated from the menu and timer service. No standalone Weather installation is needed. On first opening Weather, Utilities imports existing `state`, `units`, and `manual-home` from `.weather/` into `.utilities/weather/`, without overwriting newer files or removing the old card. After verifying your locations and forecast, you may remove the old `.weather/` folder. Weather sources retain their original MIT SPDX notices. Forecasts: Open-Meteo and MET Norway (CC BY 4.0); place search: Open-Meteo and OpenStreetMap (ODbL). Until you choose a Home City yourself, Weather asks ipwho.is at each update where your internet address is, and ipapi.co if that fails. The service that is asked sees that address. Once you have chosen a Home City, neither is asked.

"Not Loaded" means that the file with the saved cities is damaged or could not be read: they stay as they are, none is saved meanwhile, and each update tries again. If it keeps saying so, delete `weather/state` in the app's folder on the SD card with a computer to start again; where there is no such file yet, the card is write-protected or full, or the folder of the old Weather app cannot be read. The app's folder is `.q2/apps/utilities/`, or `.utilities/` on older versions of Q2 Pod.

## Unit Converter

Open **Utilities → Unit Converter**. The category, **From** and **To** are cards: press Centre on one, turn the wheel, and press Centre again; a finger can drag one up or down. The lists go round. Type the number on the keypad and the result follows. **Swap** exchanges the units, **AC** clears, **Del** removes the last character, and **+/−** changes the sign.

| Category | Units |
| --- | --- |
| Length | Kilometers, Miles, Meters, Feet, Centimeters, Inches, Millimeters, Yards, Nautical Miles, Micrometers, Nanometers, Mils, Points, Fathoms, Furlongs, Astronomical Units, Light-Years, Parsecs |
| Mass | Kilograms, Pounds, Grams, Ounces, Milligrams, Micrograms, Metric Tons, US Tons, UK Tons, Stones, Carats, Grains, Troy Ounces |
| Temperature | Celsius, Fahrenheit, Kelvin, Rankine |
| Volume | Liters, US Gallons, Milliliters, US Fluid Ounces, US Cups, US Pints, US Quarts, US Tablespoons, US Teaspoons, Metric Cups, UK Gallons, UK Quarts, UK Pints, UK Fluid Ounces, Cubic Meters, Cubic Centimeters, Cubic Feet, Cubic Inches, Cubic Yards, Oil Barrels |
| Area | Square Meters, Square Feet, Square Kilometers, Square Miles, Hectares, Acres, Square Yards, Square Centimeters, Square Inches, Square Millimeters |
| Speed | Kilometers/Hour, Miles/Hour, Meters/Second, Feet/Second, Knots, Centimeters/Second, Speed of Light |
| Time | Hours, Minutes, Seconds, Milliseconds, Microseconds, Nanoseconds, Days, Weeks, Average Months, Average Years, Decades, Centuries |
| Data | Megabytes, Mebibytes, Bits, Bytes, Kilobits, Kilobytes, Kibibytes, Megabits, Gigabits, Gigabytes, Gibibytes, Terabytes, Tebibytes, Petabytes, Pebibytes |
| Data Rate | Megabits/Second, Megabytes/Second, Bits/Second, Kilobits/Second, Kilobytes/Second, Mebibytes/Second, Gigabits/Second, Gigabytes/Second |
| Energy | Kilojoules, Kilocalories, Joules, Calories, Megajoules, Watt-Hours, Kilowatt-Hours, BTU, US Therms, Foot-Pounds, Electronvolts |
| Power | Kilowatts, Horsepower, Watts, Milliwatts, Megawatts, Metric Horsepower, BTU/Hour, Foot-Pounds/Second, Cooling Tons |
| Pressure | Bar, Pounds/Sq Inch, Pascals, Hectopascals, Kilopascals, Megapascals, Millibars, Atmospheres, Torr, mm of Mercury, Inches of Mercury, Inches of Water |
| Force | Newtons, Pounds-Force, Kilonewtons, Kilograms-Force, Grams-Force, Ounces-Force, Kips, Dynes |
| Torque | Newton-Meters, Pound-Feet, Pound-Inches, Ounce-Inches, Kilogram-Meters, Kilogram-Centimeters |
| Fuel Economy | US Miles/Gallon, Liters/100 km, UK Miles/Gallon, Kilometers/Liter |
| Angle | Degrees, Radians, Milliradians, Gradians, Arcminutes, Arcseconds, Turns |
| Frequency | Hertz, Turns/Minute (RPM), Beats/Minute (BPM), Kilohertz, Megahertz, Gigahertz, Radians/Second |
| Flow | Liters/Minute, US Gallons/Minute, Liters/Second, Milliliters/Minute, Cubic Meters/Hour, Cubic Feet/Minute |
| Density | Kilograms/Cubic m, Pounds/Cubic Foot, Grams/Cubic cm, Pounds/Cubic Inch, Pounds/US Gallon |
| Acceleration | Meters/Second Sq, Standard Gravity, Feet/Second Sq, Gals |
| Electric Charge | Milliamp-Hours, Coulombs, Amp-Hours |
| Light | Lux, Foot-Candles, Phots |
| Brightness | Nits, Foot-Lamberts, Lamberts |
| Magnetic Field | Teslas, Gauss, Milliteslas, Microteslas |
| Radiation Dose | Millisieverts, Millirem, Sieverts, Microsieverts, Rem |

Conversions run entirely offline, to nine figures. Temperatures below absolute zero are refused, and so is a fuel economy of zero or less. Units marked US and UK differ, as do decimal data units (megabytes) and binary ones (mebibytes). Calories are thermochemical (4.184 J), and average months and years are the Gregorian calendar's. For money there is the Currency Converter.

## Currency Converter

Open **Utilities → Currency Converter**. **From** and **To** are cards, as in the Unit Converter, with the most used currencies first and the others by name; the wheel turned fast moves faster through them. Type the amount on the keypad (**000** adds three zeros), and **Swap** exchanges the two. The pair you choose is there the next time.

Rates come out once a day, so they are not live trading rates, and a bank or a card adds its own fees. When the rates it has are more than a day old, the tool gets new ones over Wi-Fi as it opens; press the button that shows their date to ask again. Without a connection it says **Offline** and goes on with the last ones, which are kept in the app's `currency.txt`. It sends no amounts, currencies or account, only a request for the day's list.

[Rates By Exchange Rate API](https://www.exchangerate-api.com), or by [Frankfurter](https://frankfurter.dev) when the first does not answer; the screen says which. If neither can be reached, the reason is in `currency-error.txt` in the app's folder.
