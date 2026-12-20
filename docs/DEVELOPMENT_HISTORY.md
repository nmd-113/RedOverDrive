# Pre-release development validation

These notes record internal builds before and after the initial RedOverDrive 0.1 release. Version numbers in the validation sections identify the builds used for testing.

## Changes leading to 0.6

The UI review keeps setting titles stationary during editing, centers simple controls, removes redundant shortcuts and checks compact layouts. Section jumps release the shortcut's focus so the destination stays visible. Game search includes tracked executable paths and reports its filtered count. The documentation screenshots show the revised interface.

Driver and recovery review added the following fixes.

- Display writes require a complete monitor enumeration and reverify the selected target, owner GPU, and previously known Windows target identity.
- System telemetry can still be read when GPU metric sampling fails.
- Automatic game graphics restoration waits until popup menus and modal UI finish before changing the driver.
- Backups identify temporarily unreadable dependent values and guide a second review after applying required parent settings.
- Loading a fan recovery profile stages only changed points. Reverting the changed point clears the draft.
- Steam scans support both current and legacy library-folder formats and report unreadable, malformed, or truncated discovery. Full libraries report their capacity limit.

Independent driver and persistence reviews found no blocking issue in the implemented changes. All ten Release CTest suites passed, then focused profile and transaction checks passed again after adding legacy Steam discovery. Compact game-profile and theme/navigation checks also passed at simulated 150% and 200% DPI on the final build. An isolated real scan recorded four games without modifying the user's library. The RX 7800 XT read-only driver reports matched on all non-telemetry lines. Live hardware settings were not changed during this audit.

The two SDK lifecycle findings were addressed. Immediate and delayed Auto Tuning callbacks now use the same bounded, two-read verification, including factory status and adapter identity. Incomplete readback preserves the saved factory baseline and permits a verified, explicit factory reset when the mode is confirmed. Both delayed and completed Auto Tuning resets remain pending until two reads match the original factory state. Unexpected termination results quarantine the ADLX runtime and keep disconnected callback objects alive until process exit. The app reports that restarting is required.

Controlled tests exercise late, absent, wrong and unstable readback, missing values and factory status, GPU identity changes, delayed factory restoration, and terminal and nonterminal ADLX result codes. The production executable was checked read-only on the RX 7800 XT, with all 72 non-telemetry report lines matching. No live Auto Tuning or forced actual-driver termination failure was performed. Physical monitor hotplug and mixed-DPI testing remain separate hardware checks. The final version 0.6 Release build passed all ten CTest suites.

## Changes leading to 0.5

The interface supports a saved light theme and groups related settings into compact cards across graphics, display, and tuning pages. Existing preference formats remain readable. Game metadata edits preserve legacy graphics presets, and failed transactions retain confirmed changes for restoration retries on the original GPU. Chill presets reject a minimum above the maximum when edited.

The Release build passed all ten CTest suites, including simulated theme preferences, partial graphics restoration, and game launch checks. Hardware detection was checked read-only on an RX 7800 XT. Physical display behavior and live driver writes were not exercised in this pass.

## Changes leading to 0.4

Game Profiles group dependent values under their controlling feature. Enabling or including an active feature saves its readable options with it. Removing the feature clears the group. The launch tests verify that dependent values are applied before the game starts, including an Off toggle that the driver hides while its parent mode is inactive. Restoration verifies the dependents before resetting their parent and supports retrying a partially completed restore.

Layout checks covered local, Steam, and Epic profiles at simulated 150% and 200% scaling. They verified that the profile controls align and can be fully revealed through scrolling. The preset actions remain visible on opening the tested short window at 200%, with both saved and empty presets. The RX 7800 XT startup check used read-only driver access.

The Chill diagnostics change adds a warning when Frame Rate Target Control may cap Chill. The hardware checker tests the configured range with fresh reads and restores the original values on the same GPU. [Pull request #2](https://github.com/nmd-113/RedOverDrive/pull/2)

## Changes leading to 0.3

### Automatic graphics restoration for Steam and Epic

Game profiles can opt in to restoring the saved baseline when the configured game executable exits. Steam requires a selected executable. Epic uses its installation record by default and supports an override. The app matches a newly started process by its full executable path in the current Windows session, then verifies the preset state before restoring it on the original GPU. The library reads all previous formats. The new format records launcher tracking preferences.

Portable UI fixtures exercised both launcher protocols with separate launcher and game processes. Steam coverage included an older instance at the same path and an unrelated process with the same filename. Both cases verified restoration after the game exited with the launcher still open. The fixtures used a simulated driver and launchers.

### FreeSync on extended HDMI displays

On the RX 7800 XT, RedOverDrive 0.2 and a separate ADL query both reported FreeSync changing on Samsung HDMI before the app closed. The TV was reported to blank and change state at app exit. Applying FreeSync on an identified HDMI display in a verified extended desktop now ends and reopens the AMD session before reporting success. The reopened session verifies the selected display and the transaction's values. Display settings notifications also schedule a refresh in the app.

A local test verified both FreeSync transitions through the reconnect path and restored the starting state on the Samsung. The VG27A on DisplayPort stayed enabled. GPU Scaling, brightness, output color depth and the Pixel Format preview reported the requested values while the original driver session was open. Both monitors matched their readable baselines after restoration. The TV's on-screen VRR state still requires an on-device check. Local results are under `build/validation/freesync-extended`.

## Changes leading to 0.2

### Regression review

The game profile editor now changes the restore-on-exit option in both directions and clears the draft when the value returns to its saved state. Display writes require an unambiguous monitor ID. The display summary labels dimensions from the current signal separately from the panel's native resolution. On short work areas, the minimum window height follows the monitor's available height. Graphics groups draw dividers between rows only.

An unconfirmed Auto Tuning operation keeps its write guard on the original or ambiguously identified GPU while allowing manual tuning and presets on an independently identified adapter. New Auto Tuning requests wait for the pending operation. The reset verification compares against the recorded factory baseline for the matching automatic tuning mode.

Release passed all seven CTest suites, and Debug passed the profile and transaction checks. The simulated game launch test verifies saving restore-on-exit in both directions. Layout checks covered every page at 100%, simulated 150% and 200%, simulated 200% without driver access, and a simulated 1040-pixel work area at 200%. On the RX 7800 XT, the driver report matched on all 59 lines and the independent Auto Tuning report matched on all 17 lines. The live Undervolt GPU and Reset Shader Cache confirmations were canceled. Results are under `build/validation/recent-recheck`.

### Settings layout

Gaming opens Display settings directly. Global Graphics and game profiles share the order of common and advanced graphics options. Quick Profiles are available in Global Graphics. Game profiles show graphics controls before launch metadata and provide a shortcut to Game Details. Display puts FreeSync and scaling first, with color depth, pixel format and gamma grouped below. Resolutions remain under Display. Tuning groups Auto Tuning and driver presets above manual GPU, VRAM, fan and power controls. [AMD graphics organization](https://www.amd.com/en/resources/support-articles/faqs/DH3-012.html) · [AMD tuning organization](https://www.amd.com/en/resources/support-articles/faqs/DH3-020.html)

The layout and section links passed on the RX 7800 XT at the minimum window size at 100% scaling and in a separate build with initial layout scaled to 150%. All seven Release CTest suites passed.

The follow-up checked all pages and subpages at 880 × 580 logical pixels, including local, Epic and Steam game profiles. It used the production build at 100%, a separate build with simulated initial layout at 150% and 200%, and a 200% run with driver access disabled. The game preset actions now fit at the minimum window size, Epic profile actions have space between rows, Smart Technology shortcuts are visible without scrolling, and the System GPU entry places the device type and PCI location on a separate line.

### ADLX Auto Tuning

Performance → Tuning makes each supported Auto Tuning mode available when the selected GPU reports factory tuning, no active preset or automatic mode, and a readable tuning baseline. The worker saves a recovery profile and checks the same GPU again before calling ADLX. A completion event and fresh driver reads verify the result. Unresolved operations retain the recovery file and pause tuning writes. A factory reset after Auto Tuning compares the new values with the recorded baseline.

On the RX 7800 XT with the Driver Only installation (32.0.32029.2010, ADLX 1.5.0.124), Undervolt GPU completed and passed readback in 282 ms. The driver reported 1150 → 1125 → 1150 mV, with factory mode active again after reset. The only other difference while Undervolt was active was the tuning-mode status. All 60 initial and restored report lines matched in a separate process, and the independent capability probe confirmed all three automatic modes inactive after restoration. GPU and VRAM overclock were queried only. The production UI showed Undervolt available at factory, and the confirmation defaulted to No. All seven CTest suites passed.

### Earlier audit follow-up

The local candidate records RSR query results and lets the Driver Only failure observed on the RX 7800 XT reach the normal graphics transaction. A confirmed RSR conflict still blocks Apply. Tuning recovery verifies the previous factory or preset mode when ADLX exposes enough information. A previous automatic tuning result may require manual recovery.

Gaming applies saved graphics before opening a game. Windows launch failures trigger guarded restoration. Direct EXE launches support opt-in restoration when their process exits. Steam uses the manual restore action. The app preserves older game library formats and writes the new format when a game enables restoration on exit.

Global Graphics and Display can export readable controls and stage supported values from a backup. The display workflow requires the same identified monitor. Metrics adds CPU and RAM usage, fullscreen FPS when the driver reports it, and an on-demand CSV session log. VRAM timing options come from ADLX's supported-mode list.

The release gates include driver readback and restoration for new hardware writes, actual Steam launch, and additional GPU and Adrenalin configurations. Pixel Format now uses a timed preview backed by a driver readback. The confirmation deadline is enforced on the driver worker, so expiration can trigger restoration even when the preview cannot be seen. Native executable-level driver profiles still require a verified public API.

On the RX 7800 XT with Driver Only and the VG27A connected by DisplayPort, an independent reader confirmed RGB 4:4:4 Limited during the preview and RGB 4:4:4 Full after the interface reverted it at 15.17 seconds. The after-restore probe matched 59 baseline lines. Separate live tests read back and restored VRAM timing, Chill, Boost, and Image Sharpening after each change. CTest passed all four suites, including Keep, Revert, and timeout on the simulated driver.

Graphics and tuning now request a batched refresh when ADLX delivers a notification. Returning to the window also schedules a read. Both paths wait for pending edits and active driver operations. The RX 7800 XT Driver Only runtime delivered zero notifications to an independent observer during the Chill and power limit apply-and-restore tests. Independent reads matched all 58 baseline lines after each change was restored. The simulated driver covers the notification burst, preservation of pending edits, and the window activation fallback.

Display reports Windows color mode for each identified monitor. SDR gamma requires a one-to-one match between the ADLX display and an active Windows target. The driver rechecks that specific SDR target immediately before a gamma write or rollback. The RX 7800 XT Driver Only installation labeled both extended ADLX desktops as duplicates, so the app verifies that Windows assigns each monitor a separate source. The matcher tests cover identical extended monitors, ambiguous mappings, and shared sources.

On the RX 7800 XT, the hardware test temporarily extended the desktop and enabled HDR on the Samsung. Windows and RedOverDrive both reported HDR for Samsung and SDR for VG27A. Gamma was unavailable when Samsung was selected. On VG27A the driver read back 2.390 after a 0.010 decrease, then read all five original coefficients at 2.400 after restoration. The test restored and verified the Samsung HDR preference and the Windows layout. The final independent driver probe matched all 60 baseline lines.

The GPU picker distinguishes same-model adapters by number, type, and Windows bus location where available. Explicit selection persists through a verified Windows device instance ID. Driver transactions use an exact session identity, including LUID when the runtime exposes it. An unavailable selection requires choosing an available adapter. Tuning recovery files use a stable instance key when verified and retain lookup for unambiguous older recovery files.

Two simulated identical GPUs verified both game Launch buttons, parent and child writes, readback from the correct adapter, restoration on the original adapter, saved selection across a changed runtime key, and refusal to launch when the selected GPU disappears. A separate live portable run on the RX 7800 XT applied a saved Image Sharpening setting through Launch, read back On from the driver, and restored Off through **Restore Previous Graphics**. All 60 driver report lines matched the original state. Physical multi-GPU and hybrid systems remain outside this run.

**Gaming → Scan Games** now discovers Steam, Epic Games, and GOG through local installation records. Epic launches through its registered protocol. GOG starts the registered executable with its saved arguments. Discovery preserves existing profiles and uses store IDs to reconcile moved installations. The library format retains support for older files. The explicit scan covers all three stores, and the startup preference continues to control Steam discovery. [Epic Games installation records](https://github.com/JosefNemec/PlayniteExtensions/blob/master/source/Libraries/EpicLibrary/EpicLauncher.cs) · [GOG installation records](https://github.com/VantaCode420/SmartHdrManager/blob/main/Library.cs)

Release x64 passed all six CTest suites. Fixtures covered incomplete and malformed records, duplicate discovery, GOG relocation, and a GOG executable launched with saved arguments after a verified graphics preset. A portable UI scan preserved a customized profile and removed the standard Steamworks entry from its test library. Epic Games and GOG were validated with fixtures because the corresponding clients were unavailable on this system.

**Gaming → Global Graphics → Reset Shader Cache** is a separate action with explicit confirmation and No as the default. RedOverDrive rechecks the exact GPU and current ADLX support before calling the driver. On the RX 7800 XT with driver 32.0.32029.2010 and ADLX 1.5.0.124, both interface discovery and the read-only support query returned 0 and the button was enabled. The physical cache was left in place. [AMD Reset Shader Cache interface](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3dresetshadercache/)

A read-only native game profile investigation on the RX 7800 XT Driver Only configuration found the public ADL profile creation and assignment entry points in the installed runtime. `GetCustomization` read 24 driver areas from the system database and one from the user database. Public executable lookup returned existing system records in `CHILL`, `RIS`, and `DELAG`. The examined settings exposed property names and types, with no enumerated values or documented mapping to RedOverDrive's graphics controls. The public ADL application-list documentation also describes a dependency on an internal AMD structure. ADLX graphics setters take a GPU target and provide no executable scope. [AMD ADL Application Profiles](https://gpuopen-librariesandsdks.github.io/adl/group__APPPROFILESAPI.html) · [AMD ADLX 3D settings](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3dsettingsservices/)

Native profile editing remains blocked until a supported property and its values can be verified to affect only the intended executable. Reading a stored record alone does not demonstrate that a running game consumes the override. The diagnostic invoked only context initialization, public queries, and context cleanup. All 60 driver report lines matched before and after the probes. Local evidence is under `build/validation/native-game-profiles`.

A read-only Auto Tuning probe on the RX 7800 XT Driver Only configuration queried ADLX 1.5.0.124 directly. `GetAutoTuning` and its typed interface both succeeded. GPU undervolt, GPU overclock and VRAM overclock each returned support and an inactive state. `IsAtFactory` was true. Quiet and Balanced were available and inactive. The independent RedOverDrive report matched all 60 baseline lines, including configured GPU and VRAM frequencies, voltage, power limit and fan settings. The probe did not call an Auto Tuning start method, an ADLX setter, or `ResetToFactory`. Evidence is under `build/validation/auto-tuning-read-only`. [AMD Auto Tuning interface](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/gpu-tuning/iadlxgpuautotuning/)

The read-only probe preceded the live Undervolt GPU test and factory restoration recorded above. The completion event provides mode flags. ADLX exposes no documented cancellation method or exact generated calibration through that event. [AMD completion event](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/gpu-tuning/iadlxgpuautotuningcompleteevent/) · [AMD ResetToFactory](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/gpu-tuning/iadlxgputuningservices/resettofactory/)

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
