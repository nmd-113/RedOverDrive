# RedOverDrive 0.4

This portable Windows x64 release improves Game Profiles, graphics restoration, and the layout at higher display scaling.

## What's new

- **Grouped game presets.** A feature has one include or remove action. Enabling Radeon Chill in a profile includes both readable FPS limits, and you can edit them directly beneath the switch. The same layout applies to other features with dependent controls.
- **Preset application and restoration.** RedOverDrive enables a required mode before applying saved values that the driver hides while that mode is inactive. During restoration, it verifies the dependent values before returning their controlling feature to its previous mode.
- **High-DPI layout.** The graphics preset actions move above the help text on short windows. Dependent rows use less vertical space, and sliders stack below their values in narrower windows.
- **Radeon Chill diagnostics.** Global Graphics warns when Frame Rate Target Control can limit the configured Chill range. [Pull request #2](https://github.com/nmd-113/RedOverDrive/pull/2)

## Update from 0.3

Close RedOverDrive, extract `RedOverDrive-0.4-win-x64.zip`, and open `RedOverDrive.exe`. The app reads your existing preferences, game profiles, and recovery files. If you use `--portable`, keep your `Data` folder beside the new executable.

## Compatibility and checks

GPU controls require a compatible AMD driver with ADLX. The selected GPU and driver determine which settings are available. Game presets apply to the selected GPU while active. Automatic restoration uses Windows to track the game process.

Local, Steam, and Epic profiles were checked at simulated 150% and 200% Windows scaling. Grouped preset saving, launch, and restoration were verified with a simulated AMD driver. The portable build also detected an RX 7800 XT in a read-only startup check.
