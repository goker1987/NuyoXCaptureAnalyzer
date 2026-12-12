# OBS Studio 33.0.3 (Windows x64) test package

This is an experimental native plugin, not a validated release. Close OBS before copying files. Extract the artifact's nuyox-capture-analyzer folder into C:\ProgramData\obs-studio\plugins\ (portable OBS: plugins\ under its root). The DLL must sit directly inside the named plugin folder, not in bin/64bit. Restart OBS, select Docks > NuyoX Capture Analyzer, and add exactly one NuyoX Input Timing filter to your capture source.

Start Live Analysis or 120-second measurement. No encoder, recording or streaming is required. Stop the analyzer before editing video settings. Compare the same scene and capture configuration at OBS 120 and 60 FPS. Do not treat equal sparse luma samples as confirmed duplicate frames.

Uninstall: exit OBS and remove only the nuyox-capture-analyzer folder. In case of a startup failure, use OBS safe mode or remove the folder while OBS is closed.

Reference grid ID decoding is available; see docs/cadence-reference.md in the repository. The filter observes post-selection source frames. Not implemented: direct pre-selection capture probe, A/V calibration, automatic configuration optimization. No settings are changed by this build.
