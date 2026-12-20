# RedOverDrive

RedOverDrive is a portable Windows utility for monitoring and tuning AMD Radeon graphics. Version 0.6 refines the interface, improves game discovery and recovery, and strengthens Auto Tuning and AMD driver session verification. [Release notes](RELEASE_NOTES.md)

![RedOverDrive Home showing the selected Radeon GPU and live utilization, temperature, clock, and board power](docs/screenshots/home.png)

## Get started

1. Download the Windows x64 ZIP from [GitHub Releases](https://github.com/nmd-113/RedOverDrive/releases/latest) and extract it to a folder you can write to. When updating a portable installation, keep its existing `Data` folder next to the executable.
2. Open `RedOverDrive.exe` and check the GPU selector at the top. GPU controls require a compatible AMD driver with the ADLX runtime.
3. Use **Home** for live readings, or open **Gaming**, **Performance**, or **System / Settings** to change settings. The selected GPU, display, and driver determine which controls are available.

RedOverDrive runs without an installer or administrator elevation. The release executable needs no separate .NET, WebView2, or Visual C++ redistributable installation.

Use **System / Settings → Preferences → Light theme** to switch between the light and dark appearances. The choice is saved with your other preferences.

## Common tasks

| What you want to do | Where to go |
| --- | --- |
| Watch temperatures, clocks, power, and system load | **Home** shows live GPU readings. **Performance → Metrics** adds charts, CPU and RAM usage, fullscreen FPS where supported, and CSV export. |
| Adjust graphics settings | **Gaming → Global Graphics** groups AFMF, Chill, and sharpening under **Graphics options**, with frame limits, filtering, tessellation, and shader cache reset under **Advanced graphics**. Select **Apply** to commit staged changes. |
| Save settings for a game | **Gaming → Game Library → Profile** shows the graphics preset first and uses the same order as **Global Graphics**. Use **Game Details** for the executable and launch options. |
| Tune clocks, voltage, fans, or power | **Performance → Tuning** groups the active mode, presets, and Auto Tuning above the manual GPU, VRAM, fan, and power sections. **Performance → Profiles** handles import, export, and recovery. |
| Configure a monitor | Open **System / Settings → Display**. FreeSync and scaling are under **Display options**. **Color and output** jumps to color depth, pixel format, and SDR gamma. **Resolutions** manages custom modes. |
| Back up graphics or display controls | Open **Export Settings** in **Global Graphics** or **Display → Controls**. **Review Backup** stages compatible changes for Apply. |
| Check feature status | **Smart Technology** shows the availability and state of features such as Smart Access Memory, FreeSync, AFMF, and FSR upgrades. |

### Review edits before applying

**Apply** sends your staged changes to the selected hardware. **Discard** clears the draft and returns the controls to the last driver reading. For manual tuning, RedOverDrive saves recovery values, checks the current driver settings before applying, and verifies the result. **Load Recovery** stages saved manual values for review. **Reset to Factory** asks the driver to reset GPU tuning.

**Auto Tuning** enables the modes reported by AMD ADLX when the selected GPU is already at factory tuning. RedOverDrive saves the readable factory values, waits for the driver to finish, and reads back the active mode and tuning values. Use **Reset to Factory** to return to the original factory settings. If completion is pending, use **Refresh** with that GPU selected. RedOverDrive requires two consecutive matching, readable tuning snapshots before confirming completion. If the driver reports the requested mode but its values remain unverified, use **Reset to Factory** when available to restore the saved baseline. Other tuning changes remain blocked until verification succeeds. If the AMD driver session cannot terminate cleanly, close and reopen RedOverDrive to reconnect. [AMD ADLX Auto Tuning documentation](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/gpu-tuning/iadlxgpuautotuning/)

On a system with multiple AMD GPUs, use **Selected GPU** to choose the adapter you want to control. The menu numbers each adapter and shows its type and PCI location when available. RedOverDrive remembers a choice identified by Windows. If that adapter is unavailable, choose an available GPU before editing or applying a preset. [Windows device instance identifiers](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/retrieving-a-device-instance-identifier)

### Save and reuse a game preset

Open a game's **Profile**, edit the graphics settings or choose **Copy Current Settings**, then select **Save Profile**. **Launch** applies and verifies the saved settings on the selected GPU before starting the game. If the preset cannot be applied, the game stays closed and RedOverDrive shows the reason in the status bar. Games without a preset launch with the current settings.

Select **+** on a feature to include its current GPU state, or enable the feature in the preset. An enabled feature includes its readable, indented options, such as both Radeon Chill frame-rate limits. Edit those values directly in the group. Select **×** on the feature to remove the whole group from the preset. Returning an automatically included setting to its current GPU value clears the draft for that setting. Editing only game details leaves saved graphics values unchanged.

On short windows, **Review Preset**, **Copy Current Settings**, and **Clear Preset** appear above the help text. At narrower widths, grouped sliders move below their numeric values.

Applied settings affect all games on the selected GPU. The game and Windows determine which GPU renders it. To change the Windows preference for a local executable, open **Windows Graphics Settings** from its profile. Use **Restore Previous Graphics** on the original adapter or **Keep Current Graphics** before applying another game preset. The recovery record is available while RedOverDrive is open. If launch fails immediately, RedOverDrive attempts to restore its verified changes. If a driver transaction fails and leaves confirmed changes, **Restore Previous Graphics** allows a retry on the original adapter. Steam handles the launch request independently after it accepts the handoff.

To restore graphics automatically, open the game's **Game Details**, enable **Restore graphics when the game exits**, and save the profile. For Steam, first use **Choose Game Executable** to select the EXE that runs during gameplay. Epic defaults to the executable from its installation record. Choose a different EXE if the default starts a separate game process. Steam and Epic still launch through their clients. For a directly launched game, RedOverDrive follows the executable it starts. Keep RedOverDrive open until the game exits.

If the configured process is unavailable or does not start within two minutes, use **Restore Previous Graphics** after the game ends. RedOverDrive verifies the current values before restoring the preset on its original GPU. **Review Preset** stages supported settings in **Global Graphics** for manual Apply.

**Scan Games** reads local installation records and adds new games while preserving existing profiles. If a previously discovered Epic or GOG executable is missing after a move, a rescan can update its path using the store's game ID. Review the restoration option again after moving a game or copying your portable `Data` folder to a PC with different installation paths. The automatic scan preference continues to scan Steam when you open the library.

### Troubleshoot Radeon Chill

Chill minimum and maximum are GPU-wide AMD driver settings, not a guarantee of effective FPS in a game. The driver determines how movement affects the frame rate. RedOverDrive warns if the active Frame Rate Target Control (FRTC) may limit Chill's range; it does not silently disable FRTC. An AMD application profile, in-game limiter, or frame generation may also affect the observed FPS.

For a 40–60 FPS range that remains at 40 (or approximately 80 with 2x in-game frame generation), refresh Global Graphics to confirm both values, check FRTC, and compare the same scene with frame generation off and on. Where AMD Software is available, compare the identical global settings and check its game-specific profile.

The optional live hardware checker accepts `chill-range` to exercise 40–60, 60–60, 40–120 and 100–120 FPS transitions with fresh driver reads. It backs up and restores the original Chill range on the same GPU, then verifies the remaining driver state separately. Run it only on an idle, supported test system with Chill already enabled, in an isolated directory. It verifies configuration persistence; dynamic in-game FPS needs a separate gameplay comparison.

### Reset the shader cache

In **Gaming → Global Graphics**, select **Reset Shader Cache** and confirm the selected GPU. This clears the AMD driver's stored shaders for the selected GPU. Games rebuild shaders as needed and may load more slowly or stutter during that time. The button is disabled if the driver cannot confirm support. [AMD shader cache documentation](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3dresetshadercache/)

### Save a metrics session

Select **Start Log** in **Performance → Metrics**. RedOverDrive samples the selected GPU while the log is active, including in the background. Select **Stop Log**, then **Save Session**. The log stops at 1,800 samples or when the selected GPU changes. FPS availability depends on the AMD driver and the game's display mode.

### Restore a settings backup

Backups include the current readable controls for the selected GPU model or identified monitor. Display backups omit gamma and custom modes. Graphics backups omit system-wide controls. After opening a backup, review the staged values and select **Apply**. The driver range, current display signal, and setting dependencies are checked before changes are sent. If the driver hides dependent values until a mode is enabled, apply the required settings first, then review the same backup again.

### Test a pixel format

Select **Display → Color and output → Output pixel format**. The driver supplies the available formats for the current connection. If the picture looks correct, select **Keep Format** within 15 seconds. Select **Revert Format** to restore the previous format sooner. RedOverDrive attempts to restore it automatically if the preview expires or readback fails, and reports whether the original signal was verified. The app must remain running until restoration finishes.

### Change FreeSync on an extended desktop

Open **Display**, select the monitor if there is more than one, change **AMD FreeSync**, then select **Apply**. For an identified HDMI display in a verified extended desktop, RedOverDrive reconnects to the AMD driver during Apply and verifies the setting on that monitor. The status shows the driver's FreeSync setting. Use the monitor's own menu to check its live VRR indicator.

## Screenshots

Captured on an RX 7800 XT with example game profiles.

<details>
<summary>Game Library</summary>

![RedOverDrive Game Library with example games, search, scan, profile, and launch](docs/screenshots/game-library.png)

</details>

<details>
<summary>Game Profiles</summary>

![RedOverDrive Game Profile with Radeon Chill FPS limits and sharpening grouped beneath their feature switches](docs/screenshots/game-profile.png)

</details>

<details>
<summary>Global Graphics</summary>

![RedOverDrive Global Graphics showing Quick Profiles, Radeon Super Resolution, AMD Fluid Motion Frames, and the Advanced Settings shortcut](docs/screenshots/global-graphics.png)

</details>

<details>
<summary>GPU Tuning</summary>

![RedOverDrive Performance Tuning showing Auto Tuning, driver presets, and manual clock and voltage controls](docs/screenshots/gpu-tuning.png)

</details>

<details>
<summary>Display</summary>

![RedOverDrive Display settings showing the active signal, FreeSync, scaling, and shortcuts to Color and output and Resolutions](docs/screenshots/display.png)

</details>

## Where your data is saved

New installations store preferences, the game library, and tuning recovery files in `%LOCALAPPDATA%\RedOverDrive`. If that directory is absent, RedOverDrive reuses a development-build directory in place, checking `%LOCALAPPDATA%\RDNATuner` and then `%LOCALAPPDATA%\AdrenalinTuner`.

To keep data with your copy of the app, launch `RedOverDrive.exe --portable` from a writable folder. Keep the `Data` folder next to the executable when moving or updating a portable copy.

## Compatibility details

- RedOverDrive runs on 64-bit Windows 10 and 11. If your AMD driver installation includes ADLX, RedOverDrive can use the features that runtime exposes. AMD lists a full Adrenalin installation for Radeon Super Resolution (RSR). GPU Scaling can still be enabled or disabled when RSR status is unavailable. [AMD RSR compatibility](https://www.amd.com/en/resources/support-articles/faqs/DH3-040.html)
- RedOverDrive stores game presets and applies their saved graphics settings to the selected GPU through AMD ADLX. [AMD ADLX documentation](https://gpuopen.com/manuals/adlx/)
- Display changes require a verified display on an active AMD desktop. **Output color depth** reflects the depths available for the current signal. HDCP is a status readout. Use **Windows Display Settings** for desktop resolution, refresh rate, HDR, and monitor arrangement. [AMD display color depth](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/display/iadlxdisplaycolordepth/) · [AMD pixel format](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/display/iadlxdisplaypixelformat/) · [Windows Settings URI documentation](https://learn.microsoft.com/en-us/windows/apps/develop/launch/launch-settings)
- The Display page shows the current Windows color mode for the selected monitor. **Apply Gamma** requires a confirmed SDR connection on that monitor. An HDR monitor on a separate extended desktop can stay active. Gamma is unavailable on mirrored displays and when RedOverDrive cannot verify which Windows display the driver controls. [Windows display configuration](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-querydisplayconfig) · [AMD display gamma](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/display/iadlxdisplaygamma/)
- GPU and VRAM tuning use the documented RDNA interfaces. Smart Access Memory and system-wide Radeon Super Resolution are status readouts. Enhanced Sync and VSync are checked together because the driver can change one when the other is enabled. [AMD Enhanced Sync](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3denhancedsync/)
- RedOverDrive reads graphics and tuning settings when ADLX reports a change and when you return to its window. It waits while you have pending edits. **Refresh** is also available on demand. [AMD event notifications](https://gpuopen.com/manuals/adlx/programming-with-adlx/adlx-programming-guide/quick-start/subscribing-to-event-notifications-using-adlx/)

## Build from source

Use Visual Studio 2022 with **Desktop development with C++**, Windows SDK 10.0.26100 or newer, CMake 3.24 or newer, and AMD's ADLX SDK v2.0 at revision `1ca2dd42f1df8cbd045489b7a20013a07692a446`. Point the build at your local SDK checkout. [ADLX SDK v2.0](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/tree/v2.0) · [AMD ADLX SDK License Agreement](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/blob/v2.0/ADLX%20SDK%20License%20Agreement.pdf)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DADLX_SDK_ROOT=C:/SDK/ADLX
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cpack --config build/CPackConfig.cmake -C Release -B out
```

The application builds to `build\Release\RedOverDrive.exe`. CPack creates the x64 ZIP and its SHA-256 checksum in `out`. The ZIP includes the executable, MIT license, README, screenshots, and release notes. The AMD runtime comes from the installed driver. [CPack documentation](https://cmake.org/cmake/help/latest/module/CPack.html)

`RedOverDrive.exe --probe <report-path>` writes a read-only hardware report. Add `--no-driver` to test startup without AMD driver access. RedOverDrive uses a worker thread for ADLX requests. Unavailable readings appear as gaps in charts and empty cells in CSV exports. Configure with `-DREDOVERDRIVE_UI_TESTS=ON` to include simulated-driver launch, restoration, and refresh tests on an interactive Windows desktop.

RedOverDrive has its own implementation, branding, and assets. RadeonTuner was inspected for its project structure and licensing terms. [RadeonTuner license](https://github.com/dumbie/RadeonTuner/blob/main/License.md)

RedOverDrive is distributed under the [MIT License](LICENSE).
