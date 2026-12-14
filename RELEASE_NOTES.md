# RedOverDrive 0.1

Initial release for Windows x64. The release ZIP contains the portable executable, documentation, and screenshots. A separate SHA-256 checksum is available to verify the ZIP. GPU controls require a compatible AMD driver with the ADLX runtime.

## Highlights

- Live GPU metrics, charts, and CSV export.
- Staged graphics, clock, voltage, fan, and power settings with tuning profile import and export.
- Steam game discovery, per-title presets, and launch controls.
- Display controls including FreeSync, color depth, custom resolutions, and SDR gamma where the hardware and driver support them.

## Run and reuse development data

Extract `RedOverDrive-0.1-win-x64.zip` and start `RedOverDrive.exe`. RedOverDrive reuses preferences, the game library, and recovery files from an earlier development build when there is no RedOverDrive data directory. For a portable copy, keep the existing `Data` directory beside the executable and launch with `--portable`.

## Compatibility

Available controls depend on the GPU, display, and driver. GPU Scaling can be enabled or disabled when Radeon Super Resolution (RSR) status is unavailable. Game graphics presets are saved per title. Reviewing and applying one changes the selected GPU's global settings.
