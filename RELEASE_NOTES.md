# RedOverDrive 0.5

Portable Windows x64 release with a light appearance, clearer settings groups, and improved game preset recovery.

## What's new

- **Light theme.** Switch between light and dark in **System / Settings → Preferences**. The app remembers your choice.
- **Grouped settings.** Related graphics, display, and tuning controls use compact cards. Dependent options remain beside their controlling feature.
- **Game preset fixes.** Editing game details preserves legacy graphics values. Chill presets reject an edited minimum above the maximum.
- **Partial recovery.** If a graphics transaction fails after confirmed changes, **Restore Previous Graphics** can retry restoration on the original GPU.

## Update from 0.4

Close RedOverDrive, extract `RedOverDrive-0.5-win-x64.zip` and open `RedOverDrive.exe`. Existing preferences and game profiles are retained. For a portable installation, keep the existing `Data` folder beside the new executable.

## Compatibility and checks

Windows 10 or 11 x64 and a compatible AMD driver with ADLX are required for GPU controls. Available controls depend on the driver, GPU and display. Game presets apply GPU-wide settings to the selected adapter.

All ten Release CTest suites passed, including simulated theme preferences and game restoration. An RX 7800 XT was checked with a read-only hardware probe. Live driver writes and physical multi-monitor or DPI behavior were not tested in this release pass.

[Previous releases](https://github.com/nmd-113/RedOverDrive/releases)
