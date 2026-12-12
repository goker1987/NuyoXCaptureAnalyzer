# NuyoX Capture Analyzer

Windows x64 native OBS plugin for diagnosing irregular 60 FPS motion cadence and calibrating capture audio/video sync without recording or streaming.

## v0.1.0 development baseline

- Passive selected-source timing filter for asynchronous sources (after OBS frame selection).
- Raw OBS output timing probe and sampled luma repetition indicator.
- Separate source timestamp and monotonic callback arrival measurements.
- Live view and 120-second single-configuration measurement (10-second warm-up).
- No automatic OBS settings changes.
- Cadence step engine and synthetic tests: a 120→60 stream may have steps 3/1 without duplicates.

The reference grid provides CRC-validated frame IDs at the selected-source and raw output probes; the filter is after OBS frame selection, not a direct capture arrival tap. Sampled luma repetition is an indicator, not a verified duplicate or cadence error. Source callbacks expose frames selected by OBS, not raw capture arrival or electrical HDMI frequency. Callback timestamps and OBS media timestamps may use different clock domains.

## Build

CMake 3.24+, C++17, Visual Studio 2022 x64, matching OBS development packages (libobs, obs-frontend-api) and Qt 6 Widgets. Supply their package prefixes with CMAKE_PREFIX_PATH. See the [OBS plugin template](https://github.com/obsproject/obs-plugintemplate) for dependency setup. The Windows plugin build is not yet verified.

Core-only tests:
```sh
cmake -S . -B build -DNUYOX_BUILD_PLUGIN=OFF
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

Plugin build with matching SDK:
```powershell
cmake -S . -B build-obs -A x64 -DNUYOX_BUILD_PLUGIN=ON -DCMAKE_PREFIX_PATH="C:/obs-sdk;C:/qt-sdk"
cmake --build build-obs --config Release
```
Install only after matching the SDK to your OBS version. Add the NuyoX Input Timing filter to exactly one asynchronous capture source, open the NuyoX dock, and start a measurement. Stop analysis before changing global OBS video settings.

## Next milestones

1. Verify Windows build and probe placement on Elgato 4K X.
2. Gaming PC reference generator and robust frame ID decoder; compare source and output IDs.
3. Compare 120→120, 120→60 and 60→60 using identical motion stimulus and buffering variants.
4. A/V pulse generator, raw audio/mix detection, offset suggestion and verification.
5. Safe settings comparison with rollback, persistent profiles and long-duration tests.

No recording analysis or encoder tuning is in scope.
