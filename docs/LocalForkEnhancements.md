# Local fork enhancements

This fork keeps PiPedal's native C++/React architecture and adds a small set of local usability features.

## Global audio player

- Open from the drawer: **Menu → Audio player**.
- Lists audio files under the configured YouTube/Tracks directory (`/var/pipedal/audio_uploads/shared/audio/Tracks` by default).
- Decodes with `ffmpeg` and mixes directly into the main output after the preset chain, so playback is independent of the current preset and its plugins.
- Supports play/pause, stop, seek, volume (dB), loading progress and error messages.
- Paths are constrained to the configured audio directory; path traversal and absolute paths are rejected.
- **YouTube Music stream tab:** search songs and press **Play**. The backend runs `yt-dlp --quiet --no-warnings --no-playlist -f bestaudio[ext=webm]/bestaudio -o -` and pipes the stream into `ffmpeg`, which decodes progressively into the global player's preallocated buffer. No media file is downloaded to disk. Duration/artist metadata come from search; seek works within buffered audio. Requires `yt-dlp` and network access; direct stream URL fetching (without the pipe) is avoided because YouTube Music stream URLs can intermittently return HTTP 403 to standalone HTTP clients.

## Global Main/Aux output volume

- Two compact sliders in the main header: **Main** and **Aux** (dB).
- Values persist in `/var/pipedal/userSettings.json` (`main_output_volume_db`, `aux_output_volume_db`).
- Main gain scales the main output mix; Aux gain scales the auxiliary monitor route in the ALSA mix stage.
- On narrow screens (< 900 px) the sliders collapse into a speaker button that opens a popover.
- Dragging previews gain immediately; releasing persists the value and broadcasts it to other clients.

## Header Performance View button

- The amplifier icon in the header opens Performance View directly.
- Existing drawer entry and back navigation remain unchanged.

## Copy scenes between presets

- In the Performance View or snapshot panel choose **Copy scene**.
- Select source/destination bank, preset and one of the six scene slots.
- Both presets must have the same plugin chain (empty placeholder slots are ignored). Snapshot values are remapped to the matching plugin instance IDs in the destination preset.
- Copying to another preset is saved immediately. Copying into the current preset updates the in-memory scene and marks the preset dirty, matching PiPedal's explicit-save workflow.
- Narrow screens stack the source/destination fields into one column; short landscape screens use a full-screen dialog so all controls remain reachable.
- Deleting presets other than the current one no longer changes the selected preset.

## Additional E2E fixes

- Mobile header: tooltip wrappers no longer shrink below their icon buttons, and icon buttons use 36 px padding at ≤480 px viewports. The volume, Performance View and full-screen controls no longer overlap or clip from 360 px upward.
- Snapshot reorder: the selected-scene highlight mask is pointer-transparent, so the currently selected scene can be dragged to reorder like unselected scenes.

## Improved diagnostics logs

- Log lines include the thread name, e.g. `[ppdl_web_2]`.
- Log buffer increased from 512 to 4096 bytes to avoid truncating long messages.
- Thread-safe timestamps (`localtime_r`).
- Contextual errors for WebSocket message failures, HTTP handler failures, ExtraFeatures API failures/process timeouts, plugin errors and global audio player state changes.

## Save-preset bug fix (false dirty state on plugin state updates)

- Symptom: opening or switching presets could show `(unsaved)` and the **Save preset** button even when the user had not edited anything. It reproduced with `TooB Cab IR` while loading/reloading a preset.
- Root cause: plugins emit LV2 `state:StateChanged` notifications while restoring state/path properties; `PiPedalModel::OnNotifyLv2StateChanged()` still marked the preset dirty through `SetPresetChanged`.
- Fix: `OnNotifyLv2StateChanged()` now only refreshes `lv2State` through `OnNotifyMaybeLv2StateChanged()` and notifies clients. Explicit edit paths (`setControl`, `SendSetPatchProperty`, etc.) continue to mark the preset dirty at their entry points.
- Verified: loading/reloading preset 100 repeatedly and waiting for Cab IR state notifications now ends with `presetChanged=False`; an explicit `setControl` edit still switches it to `True`, and `loadPreset` clears it.

## PedalPi-AI response optimizations

- Deterministic fast path in the PiPedal backend answers common read-only questions without invoking the LLM: bank/preset counts and lists, preset detail/search, and pipedald service status. Reported speed is about 0.15-0.25 s instead of 7-10 s. Questions with write intent fall through to the agent.
- The AI agent now runs against OpenCode's shared background service (no `--standalone` per request) and keeps one OpenCode session per chat (`ses_pedalpi_<chat_id>`), so warm replies avoid server startup and context compaction applies to the conversation. On the Pi a `pedalpi-opencode.service` unit keeps the warm service running.
- A local MCP stdio server (`pedalpi` in the global OpenCode config) exposes read tools for banks/presets/plugins/audio status plus write tools that use the existing staging + backup + restart helper. The agent prompt requires explicit user confirmation before calling write tools.

## Validation

- Playwright responsive checks cover 1920×1080, 1280×720, 1024×768, 820×1180, 768×1024, 430×932, 390×844, 360×800 and 844×390 landscape, in dark and light color schemes.
- Header controls, dialogs and Performance View have no horizontal overflow or overlapping controls at the validated widths.
- Inline Main/Aux sliders are shown from 1024 px upward; below 900 px they collapse into the header speaker button and popover.
- Dialog controls remain within the viewport from 360 px portrait through desktop. The copy-scene dialog stacks source/destination fields below 520 px and uses a full-screen layout below 500 px height, keeping action buttons reachable in landscape.
- Header text contrast: light text over the dark header is ≈11.2:1; white controls over the light-theme purple app bar (#6750A4) exceed WCAG AA. The Performance View header icon uses `currentColor` so it stays visible in both themes.
- End-to-end suite: 85 checks passed (5 health/logs, 18 responsive contexts, 22 backend WebSocket, 36 UI Playwright, 4 HTTP ExtraFeatures) plus exact Pi state restore.
- Covered flows: audio player load/play/pause/seek/stop/volume and path rejection; Main/Aux volume persist/broadcast/preview/clamp; scene copy backend/UI with incompatible-chain rejection; save preset and save scene flows including clean `Ctrl+S`; keyboard shortcuts; snapshot drag reorder; extra HTTP endpoints; journal thread tags and hotspot failure stability.
- Known limits: the runtime-only preview gain has no WebSocket getter (persisted values and broadcast behavior are verified); viewports below 360 px are not part of the test matrix; external YouTube downloads and Wi-Fi changes are intentionally not exercised.
