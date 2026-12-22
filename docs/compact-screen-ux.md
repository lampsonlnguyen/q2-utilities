# Compact-screen utility UI design (Q2 Pod)

## Problem in v1.4.0

The eight new tools reused one generic layout of three 20px text lines over
up to seven equal-weight 110px buttons. In a 375x320 Q2 layout, that made
the result hard to see, forced the eye to scan all buttons, and placed
short-lived status messages alongside the key number.

## External design references reviewed

- **Fossify Clock:** https://github.com/FossifyOrg/Clock — large countdown,
  preset/secondary actions beneath the running timer, distinct Start action.
- **Tack Metronome Android / Wear OS:** https://github.com/patzly/tack-android
  — BPM-centric interface, beat indicators, controlled +/- adjustments.
- **Unitto:** https://github.com/sadellie/unitto — clear input and result
  values, unit labels adjacent to the value, unobtrusive swap action.
- **Fossify Calculator:** https://www.fossify.org/apps/ — paired unit values.
- **Android Wear OS UI guidance:**
  https://developer.android.com/design/ui/wear/guides/get-started/design-for-wearables
  — glanceable values and actions prioritized for reduced viewport.

These are visual interaction references, not imported Android code or assets.
The implementation remains the native Q2 Pod card app in C, with its existing
system-theme palette and original font/icon glyphs.

## Result

Screen parts at 375x320:

- System-theme title bar: y=0..25 (unchanged).
- Glanceable information/hero: y=28..185. Large, single readout and
  mode/status; a bounded progress bar or four counter channels where useful.
- Primary controls: y=190..235, a 46px-tall action row (except Metronome).
- Secondary controls: y=250..291, a 42px-tall adjustment row (except Metronome).\n- Metronome retains PR #9's classic swinging-pendulum pyramid at y=54..198,\n  with a dedicated compact button grid at y=226..318 so it does not cover\n  the pendulum artwork.
- Blank bottom edge: y=292..319; Return key handles Back.

Per-tool layouts:

| Tool | Primary hierarchy | Adjustments |
|---|---|---|
| Pomodoro | Ring that runs down around the time left, dots for the focuses done | Focus and break cards; Reset, Start/Pause, Skip |
| Countdown | Large remaining time + progress | Start, reset; +/-1 minute or 10 seconds |
| Metronome | PR #9 swinging pendulum, classic pyramid and BPM markings | Existing lower controls retain their placement and hitboxes |
| Converter | Source and result side by side, each over its unit | Category, From and To cards; keypad with Swap |
| Currency Converter | Amount and result side by side, the rate above and its source below | A button with the rates' date that gets new ones; From and To cards; keypad with 000 and Swap |
| Random | Number, dice or coin, drawn | Tabs; From and To cards; one main button |
| Date | Weekday and written date, days from today | Months, weeks and days cards; Today |
| Engineering | Circuit or battery drawing beside the results | Tabs; a card for each value |
| Stopwatch | 4x MM:SS.t readout (H:MM:SS.t past an hour) + latest four laps in a 2x2 grid | Start/Pause, Lap, Reset |
| Counter | Large count of the chosen counter | Four counters as tabs; -1, +1, Reset (asks first) |
| Binary | The number in the chosen base, the other two under it | Two large keys in binary, else a digit pad; logic row and sums |

Buttons preserve the previous action codes and engine semantics; only
their layout and visual hierarchy change. All controls remain wheel/Center/
touch accessible. High-contrast text inherits Q2 Pod's Minimal, Classic
and Modern theme settings. New assets and Android dependencies: **none**.

A card holds a value: Centre gives it the wheel, marked by arrows above and
below, and Centre or Return takes the wheel back. A tab chooses what is worked
out. Each tool opens with the wheel on its main button.

## Limitations

- Metronome is still visual-only (audio API not yet integrated).
- Q2 Pod may close idle card apps. A Stopwatch, a Pomodoro session and a Countdown go on
  without their page (all are kept in /tmp). No false promise of notifications after exit.
- No native Android app framework or Kotlin/Compose dependencies.
- Physical Q2 touch and long-session battery testing remains desirable;
  GitHub host/MIPS tests do not prove device ergonomics.
