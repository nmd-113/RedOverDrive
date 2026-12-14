# RedOverDrive

RedOverDrive is a portable Windows utility for monitoring and tuning AMD Radeon graphics. The [0.1 release](RELEASE_NOTES.md) brings live GPU readings, driver controls, display settings, and a game library into one native app.

![RedOverDrive Home showing the selected Radeon GPU and live utilization, temperature, clock, and board power](docs/screenshots/home.png)

## Get started

1. Download the Windows x64 ZIP from [GitHub Releases](https://github.com/nmd-113/RedOverDrive/releases/latest) and extract it to a folder you can write to.
2. Open `RedOverDrive.exe` and check the GPU selector at the top. GPU controls require a compatible AMD driver with the ADLX runtime.
3. Use **Home** for live readings, or open **Gaming**, **Performance**, or **System / Settings** to change settings. The selected GPU, display, and driver determine which controls are available.

RedOverDrive runs without an installer or administrator elevation. The release executable needs no separate .NET, WebView2, or Visual C++ redistributable installation.

## Common tasks

| What you want to do | Where to go |
| --- | --- |
| Watch temperatures, clocks, and power | **Home** shows live readings. **Performance → Metrics** adds charts and CSV export. |
| Adjust graphics settings | **Gaming → Global Graphics** has driver controls such as Chill, AFMF, sharpening, and anti-aliasing. Staged changes take effect when you select **Apply**. |
| Save settings for a game | **Gaming → Game Library → Profile** stores a manual graphics preset. Use **Scan Steam** or **Add Game** to populate the library. |
| Tune clocks, voltage, fans, or power | **Performance → Tuning** shows the driver presets and supported manual controls. **Performance → Profiles** handles import, export, and recovery. |
| Configure a monitor | **System / Settings → Display** has the monitor selector, FreeSync, color depth, scaling, and SDR gamma. **Resolutions** manages custom modes. |
| Check feature status | **Smart Technology** shows the availability and state of features such as Smart Access Memory, FreeSync, AFMF, and FSR upgrades. |

### Review edits before applying

**Apply** sends your staged changes to the selected hardware. **Discard** clears the draft and returns the controls to the last driver reading. For manual tuning, RedOverDrive saves recovery values, checks the current driver settings before applying, and verifies the result. **Load Recovery** stages saved manual values for review. **Reset to Factory** asks the driver to reset GPU tuning.

### Save and reuse a game preset

Open a game's **Profile**, edit the graphics settings or choose **Copy Current Settings**, then select **Save Profile**. Later, **Review Preset** loads those values into **Global Graphics**. Selecting **Apply** changes the selected GPU's driver settings for all games. **Launch** starts the game with the driver settings currently in effect. To choose a GPU for an individual Windows app, use **Windows Graphics Settings** from its profile.

## Screenshots

<details>
<summary>Game Library</summary>

![RedOverDrive Game Library with example games and controls for Steam scanning, search, profiles, and launching](docs/screenshots/game-library.png)

</details>

<details>
<summary>Global Graphics</summary>

![RedOverDrive Global Graphics showing Radeon Anti-Lag, Boost settings, and the Apply and Discard buttons](docs/screenshots/global-graphics.png)

</details>

<details>
<summary>GPU Tuning</summary>

![RedOverDrive Performance Tuning showing the driver preset menu and GPU frequency controls](docs/screenshots/gpu-tuning.png)

</details>

<details>
<summary>Display</summary>

![RedOverDrive Display settings showing the monitor selector, active signal, and SDR gamma controls](docs/screenshots/display.png)

</details>

## Where your data is saved

New installations store preferences, the game library, and tuning recovery files in `%LOCALAPPDATA%\RedOverDrive`. If that directory is absent, RedOverDrive reuses a development-build directory in place, checking `%LOCALAPPDATA%\RDNATuner` and then `%LOCALAPPDATA%\AdrenalinTuner`.

To keep data with your copy of the app, launch `RedOverDrive.exe --portable` from a writable folder. Keep the `Data` folder next to the executable when moving or updating a portable copy.

## Compatibility details

- RedOverDrive runs on 64-bit Windows 10 and 11. If your AMD driver installation includes ADLX, RedOverDrive can use the features that runtime exposes. AMD lists a full Adrenalin installation for Radeon Super Resolution (RSR). GPU Scaling can still be enabled or disabled when RSR status is unavailable. [AMD RSR compatibility](https://www.amd.com/en/resources/support-articles/faqs/DH3-040.html)
- RedOverDrive uses the documented AMD ADLX interfaces. Modern game presets are stored by RedOverDrive for manual review and GPU-wide application. [AMD ADLX documentation](https://gpuopen.com/manuals/adlx/) · [AMD ADL Application Profiles](https://gpuopen-librariesandsdks.github.io/adl/group__APPPROFILESAPI.html)
- Display changes require a verified display on an active AMD desktop. **Output color depth** reflects the depths available for the current signal. Pixel format and HDCP are readouts. Use **Windows Display Settings** for desktop resolution, refresh rate, HDR, and monitor arrangement. [AMD display color depth](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/display/iadlxdisplaycolordepth/) · [Windows Settings URI documentation](https://learn.microsoft.com/en-us/windows/apps/develop/launch/launch-settings)
- GPU and VRAM tuning use the documented RDNA interfaces. Smart Access Memory and system-wide Radeon Super Resolution are status readouts. Enhanced Sync and VSync are checked together because the driver can change one when the other is enabled. [AMD Enhanced Sync](https://gpuopen.com/manuals/adlx/adlx-sdk-references/adlx-interfaces/3d-graphics/iadlx3denhancedsync/)

## Build from source

Use Visual Studio 2022 with **Desktop development with C++**, Windows SDK 10.0.26100 or newer, CMake 3.24 or newer, and AMD's ADLX SDK v2.0 at revision `1ca2dd42f1df8cbd045489b7a20013a07692a446`. Point the build at your local SDK checkout. [ADLX SDK v2.0](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/tree/v2.0) · [AMD ADLX SDK License Agreement](https://github.com/GPUOpen-LibrariesAndSDKs/ADLX/blob/v2.0/ADLX%20SDK%20License%20Agreement.pdf)

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DADLX_SDK_ROOT=C:/SDK/ADLX
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cpack --config build/CPackConfig.cmake -C Release -B out
```

The application builds to `build\Release\RedOverDrive.exe`. CPack creates the x64 ZIP and its SHA-256 checksum in `out`. The ZIP includes the executable, README, screenshots, and release notes. The AMD runtime comes from the installed driver. [CPack documentation](https://cmake.org/cmake/help/latest/module/CPack.html)

`RedOverDrive.exe --probe <report-path>` writes a read-only hardware report. Add `--no-driver` to test startup without AMD driver access. The native C++20 Win32 app uses a worker thread for ADLX requests. Live telemetry runs on Home and Metrics, and unavailable readings appear as gaps in charts and empty cells in CSV exports.

RedOverDrive has its own implementation, branding, and assets. RadeonTuner was inspected for its project structure and licensing terms. [RadeonTuner license](https://github.com/dumbie/RadeonTuner/blob/main/License.md)
