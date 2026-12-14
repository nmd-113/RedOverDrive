# Pre-release development validation

These notes record internal builds that preceded the initial RedOverDrive 0.1 release. Version numbers in this document identify the builds used for testing.

## Release x64 validation

The local RX 7800 XT used Windows driver `32.0.32029.2010` and ADLX `1.5.0.124`. ADLX exposed Chill minimum and maximum of 75 and 140 FPS, sharpening strength of 80%, a 60 FPS target, and four vertical-refresh modes. The app read live telemetry, enumerated two displays, and reported FreeSync on the active VG27A.

CTest passed checks for stale baselines, missing rollback reads, target changes, invalid inputs, profile storage, recovery selection, preference and library migrations, and CSV formatting. The Windows smoke test covered all five sections, scrolling and staging slider edits, profile export and import without applying tuning, and starting and closing with driver access enabled and disabled. Layout screenshots were inspected at 1320 × 890 and 880 × 580 at 100% Windows scaling.

An isolated portable instance preserved unreadable preference and game files across startup and shutdown, passed saved launch arguments to a test executable, and exported populated telemetry through the native save dialog. It saved the background monitoring and Steam discovery options and reopened on the selected Metrics page. A live test applied VSync Always off and restored the original mode. Separate ADLX sessions confirmed the change and verified that the restored graphics, tuning, and display values matched the baseline.

The Display tab was checked with the active VG27A and the inactive Samsung. The inactive display disabled Apply. A separate game-profile test captured live graphics, edited Chill's maximum from 140 to 141 FPS in the profile, saved and reopened the library, then staged the saved value. A fresh driver probe still read 140 FPS. The same test relinked the game's executable and verified launch arguments reached the replacement executable.

### Live RX 7800 XT tuning and FreeSync

The original GPU was at factory tuning, with no active preset or automatic tuning mode. Each case applied one change while the GPU was idle and read back the result. The test restored and verified the original settings and tuning mode before moving on. The hardware harness is an explicit build target and is excluded from CTest.

| Test | Verified temporary value |
| --- | --- |
| GPU minimum | 500 → 501 MHz |
| GPU maximum | 2625 → 2624 MHz |
| GPU voltage setting | 1150 → 1149 mV |
| Maximum VRAM | 2438 → 2440 MHz |
| Fan curve | 50 °C point, 32% → 33% |
| Zero RPM | Enabled → disabled |
| Power limit | 0% → −1% |
| Balanced | Driver reported Balanced |
| Quiet | Driver reported Quiet and a −6% power limit |
| VG27A FreeSync | Enabled → disabled |

These are configured driver values. The test did not benchmark the GPU or measure physical clock rate or voltage changes under load. Physical multi-GPU operation, higher DPI, and live writes to the new scaling and custom color controls remain unverified.

### 0.4.0 recheck

The review fixed a dangling reference in GPU Scaling Off and routed a failed final read-back through guarded rollback. Graphics dependency checks distinguish unsupported controls from unreadable state. Edits remain staged after a rejected write when the driver baseline is unchanged. Cancelling a tuning preset leaves the draft intact. Older profile files containing a full PCI instance path are normalized to a model identifier when opened.

The driver reported Boost minimum resolution, anti-aliasing mode, morphological anti-aliasing, anisotropic filtering, tessellation mode, and AMD Fluid Motion Frames status on the RX 7800 XT. Sharpen Desktop, FreeSync HDR color accuracy, and Dynamic Refresh Rate Control were unavailable on the active configuration. The new setters were not exercised on hardware in this recheck. [AMD 3D Graphics interfaces](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/)

Release and Debug x64 passed CTest. The Windows UI checks covered all five sections with and without ADLX at 1320 × 890 and 880 × 580, both at 100% scaling. They also covered case-insensitive game search, keeping a rejected graphics edit staged without changing the driver, blocking writes on the inactive Samsung, and game profile capture, persistence, executable relinking and launch.

### 0.4.1 maintenance

ADLX operations now compare a fresh snapshot with both the requested values and the settings guarded against side effects. An unverified rollback retains its recovery file. The profile and game-library writers reject invalid data before replacing an existing file.

Returning an edit or slider to its driver value clears the pending change. The window remembers whether it was maximized when it closes while minimized, and scroll clamping removes controls from the old viewport layout.

Release and Debug x64 passed CTest, including fresh rollback disagreement and preservation of valid files after malformed saves. UI smoke checks covered all five sections at normal and minimum sizes with and without ADLX. They also confirmed that a reverted slider does not prompt before navigation and that closing while minimized preserves maximization. No hardware writes were performed. A read-only probe matched 18 driver settings against the previous recorded baseline.

### 0.4.2 original brief recheck

The app remains a portable, independent C++20 and Win32 implementation. GPU and display operations use a serialized ADLX worker. The original AMD desktop app was unavailable for a matched screenshot comparison. The five current sections cover the original monitoring, tuning, and settings goals. Record & Stream was removed at the user's request.

The main workflow gap is driver-level per-executable graphics profiles. The library stores per-title settings and stages those values for explicit GPU-wide Apply. Steam is the only automatically discovered launcher, and other games can be added by executable. Home quick profiles stage a few documented controls. Native HYPR-RX, legacy GPU performance-state tuning, and configurable Smart Access Memory, Radeon Super Resolution, and AMD Fluid Motion Frames remain outside the current control set. Color depth, pixel format, and HDCP are readouts. [AMD ADLX 3D Graphics](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/) · [AMD ADL Application Profiles](https://gpuopen-librariesandsdks.github.io/adl/group__APPPROFILESAPI.html)

The recheck added automatic device and display refresh, direct profile access from Home's recent games, and a stricter display write guard. It corrected preset results to report verified success and distinguish a pending recovery file from a promoted backup. A regression check covers displays with native mode data but unknown attachment, as well as attached displays with no verified identity.

Release and Debug x64 passed CTest. Windows checks covered the five sections, recent games, search, game profile persistence, executable relinking, tuning profile export and import without Apply, and display selection at 100% scaling. The active VG27A permitted Apply, and the inactive Samsung disabled it. Posted Windows device, display, and resume notifications coalesced into one refresh, which waited for a tuning draft to return to its baseline. Physical sleep, hot-plug, and multi-GPU configurations were outside this test. Before and after read-only RX 7800 XT probes agreed on 38 reported settings or availability states.

One Release run on the RX 7800 XT showed the first window at 159 ms and finished device detection by 396 ms. On the Smart Technology page the process used a 26.1 MiB working set and recorded no CPU time during an eight-second sample. This sample describes a page without live telemetry.

### 0.4.3 interface recheck

The original brief provided the reference for the five-section hierarchy and dark styling. AMD's published tuning and graphics guides were used to compare the workflows. The app keeps its own native Windows layout and original branding. The AMD desktop interface was unavailable for a matched screenshot comparison. Record & Stream remains removed. [AMD Performance Tuning](https://www.amd.com/en/resources/support-articles/faqs/DH3-020.html) · [AMD Graphics Settings](https://www.amd.com/en/resources/support-articles/faqs/dh3-012.html)

Global Graphics, Display, and Tuning now reserve a fixed area for Apply and Discard. Game profiles use that space for Save Profile and Discard. The actions are disabled until there is an edit. Narrow layouts keep the numeric sliders and move them below the value controls. The game library opens a single profile editor, and tuning import, export, and recovery are grouped under **Performance → Profiles**.

The pass removed the duplicate library view, the Settings tab that only redirected to tuning profiles, and decorative or repeated text on Home and in the status bar. It also condensed the GPU overview, moved Preferences actions into their card, enlarged recent-game buttons, and simplified the pages shown when AMD hardware is unavailable.

Release and Debug x64 passed CTest. The Windows layout pass covered 11 views across the five sections at 1320 × 890 and 880 × 580 at 100% scaling, with the RX 7800 XT and with driver access disabled. It verified that the action bar stays visible during scrolling, that returning edits to baseline disables it, and that keyboard page keys reach the tuning slider. Monitor selection, game profile save and relink, and tuning profile import and export passed separately. All 38 reported settings or availability states matched in read-only probes before and after the checks. Physical mixed-DPI layouts were outside this pass.

### 0.4.4 control and feature recheck

Scrolling updates control positions without repainting between moves. Sliders and switches have antialiased edges and larger handles. Empty text fields use a smaller prompt aligned with the typed text. Dropdowns use the app's dark palette. Related controls follow the staged switch, and switching a feature off discards its pending dependent edits.

**Gaming → Global Graphics** adds AFMF and its documented algorithm, search, performance, and fast-motion controls. AFMF settings apply system-wide. AMD exposes algorithm selection through ADLX and the option appears only when the driver supports it. FSR upscaling and frame-generation upgrades have separate controls. **Settings → Display** adds capability-checked color-depth selection. [AMD AFMF controls](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3damdfluidmotionframes1/) · [AMD FSR Upscaling Upgrade](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3dfidelityfxsuperresolution/) · [AMD FSR Frame Generation Upgrade](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3dsettingsservices3/getfidelityfxframegenupgrade/)

On the RX 7800 XT with ADLX 1.5.0.124, the VG27A reported 6, 8, and 10 bpc, with 8 bpc active. The driver reported AFMF off, exposed its search, performance, and fast-motion parameters, and reported FSR Upscaling Upgrade on. AFMF algorithm selection and FSR Frame Generation Upgrade were unavailable on this configuration. RadeonTuner also describes per-application driver profiles, custom resolutions, display gamma, and FSR library replacement. Those workflows remain outside this build. [RadeonTuner changelog](https://github.com/dumbie/RadeonTuner/blob/main/Readme.md)

Release and Debug x64 passed CTest. At 100% Windows scaling the UI check sampled 108 frames during rapid scrolling on the live game profile, Global Graphics, and Tuning pages, with no white flash detected in the sampled areas. It also checked the dark dropdown with and without driver access, staged and discarded 6 bpc, and verified that related controls follow staged switches. The 11-view regression pass succeeded at 1320 × 890 and 880 × 580 in both driver modes. All 46 reported driver values or availability states matched in before and after probes. The new hardware setters and mixed-DPI layouts were outside this test.

### 0.4.5 display controls

- **System / Settings → Display → Resolutions** lists custom modes and adds progressive modes with CVT reduced blanking when ADLX can read the saved list and active signal. **Controls** and **Resolutions** share the display selector. Width must be a multiple of eight. Open **Windows Display Settings** to select a saved mode. The app protects a mode in use from deletion and verifies the mode list and signal after each change. [AMD ADLX custom resolutions](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/display/iadlxdisplaycustomresolution/)
- **System / Settings → Display** includes SDR gamma from 1.600 to 2.800 when the driver exposes a restorable gamma state and Windows confirms SDR on every active display. **Apply Gamma** submits that value independently of the other display controls. **Restore Previous Gamma** restores the original state from this app session as long as the driver still reports the last applied value. [AMD ADLX display gamma](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/display/iadlxdisplaygamma/)
- Game profiles show when Radeon per-executable overrides are unavailable. ADL documents assigning an executable to a profile, but its public APIs do not expose the supported modern Radeon settings and their valid values. The saved per-game values still stage for GPU-wide Apply. [AMD ADL Application Profiles](https://gpuopen-librariesandsdks.github.io/adl/group__APPPROFILESAPI.html)

Live RX 7800 XT and VG27A checks used ADLX 1.5.0.124. Gamma read back at 2.390 after a 0.010 decrease, then all original coefficients read back at 2.400. The driver read back the temporary 2560 × 1440 at 141 Hz custom mode while the active desktop stayed at 144 Hz. Removing it restored the original empty list and the active mode was verified again. The hardware harness verifies restoration before reporting success in each case.

Release and Debug x64 passed CTest. The new views and unavailable states were checked at 1320 × 890 and 880 × 580, with the RX 7800 XT and with driver access disabled. A final driver read matched all 53 hardware comparison lines, including the gamma coefficients and active mode. Hardware coverage is this RX 7800 XT and VG27A configuration at 100% Windows scaling.

### 0.4.6 scroll and click repaint

The attached recording showed bright rectangles over child controls during a held scrollbar drag. The app now moves existing controls together, completes the redraw before processing the next movement, and buffers button and slider painting. Native child HWNDs and their keyboard focus behavior are preserved during ordinary scrolling.

A real pointer regression check found six frames with large bright areas in the 0.4.5 Global Graphics drag sample. The final 0.4.6 build detected none in 1,400 sampled frames across held scrollbar drags and repeated switch clicks at 1320 × 890 and 880 × 580. The check confirmed that the page controls moved while Apply stayed fixed. The earlier line-scroll check exercised a different input path.

### 0.4.7 scaling and game presets

The viewport and its controls now use the same scaled scrollbar offset at fractional Windows scaling. Fonts update before the layout repaint. The Game Profile editor describes the manual graphics preset, the scope of Apply in Global Graphics, and the availability of automatic settings on launch.

The UI check covered all 13 views at the 880 × 580 logical minimum window size, including a populated game library. Held scrollbar drags and real pointer clicks at 100%, 125%, and 150% Windows scaling produced zero large white flashes in 5,193 sampled frames. An already-open window relaid out at each scale, and Windows returned to its original scale. A portable game library verified copying, saving, reopening, reviewing, discarding, and clearing a preset. Debug and Release checks passed, and 56 driver and display readback lines matched before and after the audit. Local results are under `build/validation/0.4.7`.

### 0.4.8 scrolling and Display layout

Wheel scrolling follows the Windows distance setting and animates at the current monitor’s refresh interval when Windows animations are enabled. The scrollbar thumb tracks the pointer directly. Game Library and saved-resolution scrolling only rebuild their visible button ranges when needed, and fixed controls stay outside the scroll repaint.

Display now includes SDR gamma alongside the selected monitor and its other controls. Gamma has a dedicated apply action, and a pending adjustment in either section can be reviewed independently. Smaller text gives the existing rows and control targets more space, including at higher Windows scaling.

On the 144 Hz VG27A at 100% scaling, a 60-pixel wheel notch showed 14 distinct positions in 0.4.8 and one in 0.4.7. At 150% scaling the same notch showed 13 positions over 90 physical pixels. Held drags, clicks, and animated wheel samples across 12 views showed zero large flashes in 3,526 sampled frames. Display and gamma drafts were checked without writing to the driver, and 56 stable readback lines matched. Debug and Release checks passed. Local results are under `build/validation/0.4.8`.

A follow-up on the RX 7800 XT applied gamma 2.390 through the merged Display page and restored the original 2.400 through the same page. Independent driver queries verified the temporary value and matched all 53 baseline report lines after restoration, including all five original gamma coefficients. A staged FreeSync edit remained pending through both operations and was discarded. Evidence is under `build/validation/0.4.8/live-gamma`.

### 0.4.9 Display navigation

Custom resolutions are now a subsection of Display. Controls and Resolutions share the monitor selector and guard unsaved edits when switching sections. Navigation, draft confirmation, and active and inactive monitor states passed at 100% and 150% scaling. The driver-disabled path and Debug and Release checks also passed. Local results are under `build/validation/0.4.9`.

### 0.4.10 focus indicators

Mouse clicks on buttons, tabs, switches, and sliders leave the control focused without drawing an outline. Keyboard navigation uses a solid focus outline. Mouse and keyboard behavior was checked at 100% and 150% scaling, with a separate check of the tuning slider on the RX 7800 XT. Driver readbacks matched before and after the slider check. Local results are under `build/validation/0.4.10`.

### 0.4.11 slider input

The mouse wheel scrolls the page over a slider, including while the slider has keyboard focus. Dragging, arrow keys, and the step buttons still adjust values. The tuning slider was checked on the RX 7800 XT at 100% and 150% scaling. Local results are under `build/validation/0.4.11`.

### 0.4.12 regression recheck

**Add Mode** becomes available once width, height, and refresh rate each contain a positive whole number. A quick regression pass exercised all 12 views and used portable test data for the game library, profile and recovery staging, telemetry export, and preferences. Preset and factory-reset failure recovery still depends on a manual-values backup. A driver that partially changes the tuning mode before returning an error can require a separate mode change to recover. Local results are under `build/validation/0.4.11/quick-audit`.

### 0.4.13 game profile controls

Game profiles use the same switches, dropdowns, sliders, and numeric controls as Global Graphics for editable GPU-local settings. Editing a value includes it in the preset. **Include** copies the current GPU value into the preset, and **Clear** lets the preset leave that setting unchanged. **Save Profile** keeps the selections. Dependent controls follow the switches in the profile. The profile workflow passed at 100% and 150% scaling. Local results are under `build/validation/0.4.13`.

### 0.4.14 UI recheck

Game profiles use compact **+** and **×** row actions to include the current GPU value or clear the saved value. Hovering over an icon shows the action and setting name. The buttons support keyboard activation and expose the same name to assistive technology.

Slider thumbs now track their displayed values on page load, after numeric edits, and after discarding changes. Home cards and metric charts align on the same grid, and the chart titles fit at the minimum window width. The Resolutions tab offers a **Windows Display Settings** shortcut when AMD custom modes are unavailable.

The UI recheck covered all 12 views at 100% and 150% scaling and the driver-disabled path at 100%. The visual slider check compared the displayed thumb with the staged value and verified that Discard restores the original position. Local results are under `build/validation/0.4.14`.

### 0.4.15 graphics settings that depend on a mode

Selecting **Override application settings** under Tessellation Mode enables **Maximum tessellation level** when the driver reports a readable value. Global Graphics and Game Profiles also expose anti-aliasing level and method and anisotropic filtering level. Anti-aliasing level requires Override, morphological anti-aliasing requires Enhance or Override, and anisotropic filtering level requires its parent switch. Enhanced Sync requires **Wait for vertical refresh** set to **Always off**. [AMD graphics settings](https://www.amd.com/en/resources/support-articles/faqs/DH3-012.html)

If the driver reports a level only after its parent setting takes effect, apply that parent setting in Global Graphics first. Presets keep saved values for inactive controls and skip those values during review.

Staged dependency checks passed at 100% and 150% scaling on RX 7800 XT, including tessellation presets and discarding an inactive draft. The 12-view regression and Debug and Release tests passed. Driver settings matched before and after the checks. Local results are under `build/validation/0.4.15`.

### 0.4.16 icon refresh

The app uses an original coral chip with two offset tuning sliders for its header, window, and Windows file icon. The resource includes 13 native sizes from 16 to 256 px and can be rebuilt with `tools/Generate-AppIcon.ps1`. Navigation, dropdowns, and common actions use a consistent set of DPI-scaled icons. Labeled buttons keep their text, and icon-only controls retain their accessible names. [Windows app icon construction](https://learn.microsoft.com/en-us/windows/apps/design/style/iconography/app-icon-construction)

Windows icon loading and the updated controls were checked at 100%, 125%, and 150% scaling. The window updates its icon sizes when scaling changes while the app is open. Local verification and previews are under `build/validation/0.4.16`.

Release and Debug x64 passed CTest. The layout smoke check covered 11 views at both sizes at 100% Windows scaling, with and without AMD driver access. The final read-only probe matched 51 static driver read-back lines.
