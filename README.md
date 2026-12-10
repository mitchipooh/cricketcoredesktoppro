# CricketCore Desktop Pro

Native Windows C++ / Qt 6 / Direct3D 11 / FFmpeg broadcast studio and companion Android camera apps for live cricket production.

## Repository Structure

- **`engine/`** — Core C++ broadcast engine (`BroadcastEngine`, `D3D11Compositor`, `AudioEngine`, `OutputPipeline`, `PhoneCameraServer`, `SceneGraph`, `FFmpegMediaSource`, `ScreenCaptureSource`).
- **`app/`** — Qt 6 desktop studio UI (`MainWindow`, responsive dockable panels, Audio Mixer with per-source volume/mute/VU, Instant Replay, Video Switcher, Match Sync & Broadcast Overlays, PocketBase session integration).
- **`cricket/`** — Cricket scoring/match data helpers.
- **`installer/`** — Windows installer scripts/config.
- **`mobile/CricketCoreCam/`** — Original Android Camera2 + MediaCodec companion camera app (`pro.cricketcore.cam`).
- **`mobile/CricketCoreCamPro/`** — Enhanced Android companion camera app (`pro.cricketcore.cam.pro`) with OpenGL ES 3.0 live preview + encode pipeline, hybrid 1x–20x optical/digital zoom, OIS/EIS stabilization, directional super-resolution, edge-preserving denoise, and brightness controls.
