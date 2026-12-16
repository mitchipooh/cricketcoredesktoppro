# CricketCore Desktop Pro

Native Windows C++ / Qt 6 / Direct3D 11 / FFmpeg broadcast studio and companion Android camera apps for live cricket production.

## Repository Structure

- **`engine/`** — Core C++ broadcast engine (`BroadcastEngine`, `D3D11Compositor`, `AudioEngine`, `OutputPipeline`, `PhoneCameraServer`, `SceneGraph`, `FFmpegMediaSource`, `ScreenCaptureSource`).
- **`app/`** — Qt 6 desktop studio UI (`MainWindow`, responsive dockable panels, Audio Mixer with per-source volume/mute/VU, Instant Replay, Video Switcher, Match Sync & Broadcast Overlays, PocketBase session integration).
- **`cricket/`** — Cricket scoring/match data helpers.
- **`installer/`** — Windows installer scripts/config.
- **`mobile/CricketCoreCam/`** — Original Android Camera2 + MediaCodec companion camera app (`pro.cricketcore.cam`).
- **`mobile/CricketCoreCamPro/`** — Enhanced Android companion camera app (`pro.cricketcore.cam.pro`) with OpenGL ES 3.0 live preview + encode pipeline, hybrid 1x–20x optical/digital zoom, OIS/EIS stabilization, directional super-resolution, edge-preserving denoise, and brightness controls.

## Scheduled YouTube broadcasts and chat

In Settings > Stream (YouTube / RTMP), choose **Select scheduled YouTube stream**. Import the JSON credentials for a Google Cloud OAuth client of type **Desktop app**, with YouTube Data API v3 enabled. Configure the OAuth consent screen and add your Google account as a test user if the project is in testing. Sign in in your system browser and select an upcoming broadcast.

The picker uses `youtube.readonly`, PKCE and a loopback callback. Credentials and access tokens are held only while the picker is open; sign in again to pick another broadcast. Scheduled broadcasts are paginated. The broadcast must already have an RTMP encoder stream bound in YouTube Studio. Its existing ingestion address and stream key become a scheduled YouTube target (selecting again replaces that target). Review other enabled targets to avoid duplicate output to YouTube. Stream keys are saved by the existing Windows DPAPI profile storage.

**Save & Apply** also opens the selected broadcast's YouTube pop-out chat in the existing **Live Chat** dock, available under the View menu. The chat URL is saved with the studio profile. This is YouTube's interactive web chat view; chat messages are not polled through the Data API. YouTube may require a separate web sign-in to post messages, and chat must be enabled for the broadcast. Canceling Settings does not apply the selected target or chat. The app sends video using Go Live; broadcast transitions remain controlled in YouTube Studio (or by its auto-start settings).

API references: https://developers.google.com/youtube/data/reference/rest/v3/liveBroadcasts/list and https://developers.google.com/identity/protocols/oauth2/native-app
