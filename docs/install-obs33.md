# OBS Studio 33.0.3 (Windows x64) test package

This is an experimental native plugin, not a validated release. Close OBS before copying files. Extract the artifact's nuyox-capture-analyzer folder into C:\ProgramData\obs-studio\plugins\ (portable OBS: plugins\ under its root). The DLL must sit directly inside the named plugin folder, not in bin/64bit. Restart OBS, select Docks > NuyoX Capture Analyzer, and add exactly one NuyoX Input Timing filter to your capture source.

Start Live Analysis or 120-second measurement. No encoder, recording or streaming is required. Stop the analyzer before editing video settings. Compare the same scene and capture configuration at OBS 120 and 60 FPS. Do not treat equal sparse luma samples as confirmed duplicate frames.

Uninstall: exit OBS and remove only the nuyox-capture-analyzer folder. In case of a startup failure, use OBS safe mode or remove the folder while OBS is closed.

Reference grid ID decoding is available; see docs/cadence-reference.md in the repository. The filter observes post-selection source frames. Not implemented: direct pre-selection capture probe, automatic configuration optimization. No settings are changed by this build.


## Controlled cadence test
On Gaming PC open reference-generator.html locally, fullscreen on the gaming display. Test a capture-only scene, no overlays/crop. Keep capture fixed at 120 FPS for 120 and 60 OBS output tests; enter 120 in the configured capture field. For nominal 240Hz generator the plugin computes expected ID step 2 at OBS 120 and 4 at OBS 60. Change nominal Hz in Details if needed. Then repeat at capture 60 / OBS 60. Copy measurement report. Browser refresh is not a hardware clock; selected-source probe is after OBS frame selection.

## Audio sync
Play AV-calibration.mkv full-screen on the gaming PC (normal speed, no player audio delay), with audio going through the actual HDMI or Line-In route. Select the active OBS audio source. The plugin selects an existing isolated track automatically. If none is available, enable the session checkbox allowing temporary isolation of track 6; the plugin restores previous routing when the test ends. Do not start outputs or change routing during calibration. Start playback and then live audio sync. The estimate updates with every matched pulse; Stop whenever stable (120 seconds recommended). The clip lasts 150 seconds; stop before it ends. A safety limit ends the session after 480 seconds. The video source filter is not needed for Audio Sync. Do not loop during the test. Stop streaming/recording/replay buffer. The video center box and 1kHz tone share media PTS; the player, display capture and audio device path may introduce additional latency. The result measures OBS mixed output timestamps, not callback arrival times. Positive A/V residual means audio is late; suggested absolute offset = existing offset minus residual. Apply only after review and verify with a second run. Video frame quantization and player bias limit absolute accuracy. No recommendation for poor pairing/track conflicts. Avoid high contrast test patterns if sensitive to flashing light.
