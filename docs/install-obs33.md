# OBS Studio 33.0.3 (Windows x64) test package

This is an experimental native plugin, not a validated release. Close OBS before copying files. Extract the artifact's nuyox-capture-analyzer folder into C:\ProgramData\obs-studio\plugins\ (portable OBS: plugins\ under its root). The DLL must sit directly inside the named plugin folder, not in bin/64bit. Restart OBS, select Docks > NuyoX Capture Analyzer, and add exactly one NuyoX Input Timing filter to your capture source.

Start Live Analysis or 120-second measurement. No encoder, recording or streaming is required. Stop the analyzer before editing video settings. Compare the same scene and capture configuration at OBS 120 and 60 FPS. Do not treat equal sparse luma samples as confirmed duplicate frames.

Uninstall: exit OBS and remove only the nuyox-capture-analyzer folder. In case of a startup failure, use OBS safe mode or remove the folder while OBS is closed.

Reference grid ID decoding is available; see docs/cadence-reference.md in the repository. The filter observes post-selection source frames. Not implemented: direct pre-selection capture probe, automatic configuration optimization. The video cadence dock is passive; the separate Auto Render Delay filter saves its verified video delay.


## Controlled cadence test
On Gaming PC open reference-generator.html locally, fullscreen on the gaming display. Test a capture-only scene, no overlays/crop. Keep capture fixed at 120 FPS for 120 and 60 OBS output tests; enter 120 in the configured capture field. For nominal 240Hz generator the plugin computes expected ID step 2 at OBS 120 and 4 at OBS 60. Change nominal Hz in Details if needed. Then repeat at capture 60 / OBS 60. Copy measurement report. Browser refresh is not a hardware clock; selected-source probe is after OBS frame selection.

## Automatic render delay
Disable or remove the existing OBS Render Delay (gpu_delay) filter on the capture source to avoid double delay. Add **NuyoX Auto Render Delay**, choose Line IN or HDMI audio, and press Calibrate while AV-calibration.mkv plays fullscreen on the gaming PC. Use a capture-only program scene without overlays. Stop recording, streaming and replay buffer first. The filter temporarily isolates a mixer lane if needed and restores routing on finish/cancel. Audio sync offset is never changed; set it to the normal value (usually zero). Calibration measures zero video delay, then a known approximately 100ms delay, then verifies the calculated delay before saving it. Cancel or failure retains the prior filter value. GPU buffering is frame-quantized and limited to 250ms; GPU memory and rendering costs depend on resolution and FPS. The player and physical path may still introduce bias; hardware validation is pending. The Video dock is exclusively for cadence; NuyoX Input Timing remains a passive optional probe for that task.

## Live timing and CSV
Select Start live analysis while playing normally. The rolling 10-second display targets ~60 FPS redraw, independent of producer frequency. It records every observed selected-source timestamp, OBS tick and raw output callback to a CSV in the application data log folder. No pixels are compared in live mode. The worker thread writes CSV and flushes periodically; queue drops and disk errors are surfaced. The selected-source filter is after OBS frame selection, so ingress rate, queue depth, actual frame selection decisions and physical presentation are not measured; no A/V drift inference is made. Raw output activation can add GPU work; compare with the analyzer disabled. Stop freezes the graph and flushes the log. Reset clears the view, not saved logs. Each session has a distinct file.
