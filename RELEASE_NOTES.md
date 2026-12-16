# RedOverDrive 0.2

This Windows x64 update adds AMD Auto Tuning, improves game preset launch and recovery, and reorganizes graphics and display settings. The portable ZIP includes the executable, license, documentation, and screenshots. A separate SHA-256 checksum verifies the download.

## Highlights

- **Tuning** offers AMD Auto Tuning on supported GPUs at verified factory settings. Adapter selection distinguishes identical GPU models when Windows identifies each device.
- **Gaming** discovers Steam, Epic Games, and GOG titles. Launch applies and verifies the game's saved graphics preset on the selected GPU. For games started directly by executable, the app can restore previous settings when the process exits.
- **Display** groups FreeSync and scaling separately from color controls. Pixel Format uses a timed preview with automatic reversion. Gamma checks the selected monitor's SDR state independently of other displays.
- **Global Graphics and game profiles** share a settings order. Graphics and display settings can be backed up. Reset Shader Cache asks for confirmation.
- **Layout** improves navigation and readability at high DPI. Settings groups show dividers between rows. **Metrics** adds CPU and RAM readings, fullscreen FPS where supported, and CSV session logging.

## Update from 0.1

Close RedOverDrive, extract `RedOverDrive-0.2-win-x64.zip`, and start `RedOverDrive.exe`. Existing preferences, game profiles, and recovery files remain available. If you use `--portable`, keep the existing `Data` folder beside the new executable.

## Compatibility

GPU controls require a compatible AMD driver with ADLX. Available controls depend on the GPU, display, and driver. GPU Scaling can be enabled or disabled when the driver reports RSR unavailable. Each saved game preset applies to the selected GPU's global settings. Use **Restore Previous Graphics** after a game launched through Steam or Epic Games.
