# Third-Party Licenses — Cricket Core Desktop Pro

Cricket Core Desktop Pro is a clean-room C++20 Windows broadcast studio. It does **not** use GPL-licensed OBS (`libobs`) or `x264` code.

## Dynamically Linked Libraries
- **Qt 6** — GNU Lesser General Public License v3 (LGPLv3), dynamically linked as shared DLLs. Users may replace the Qt 6 DLLs with compatible versions per LGPLv3.
- **FFmpeg (Milestone 2+)** — GNU Lesser General Public License v2.1+ (LGPLv2.1+), compiled without `--enable-gpl` and dynamically linked as shared DLLs.
- **Windows SDK (Direct3D 11, DXGI, Media Foundation, WASAPI, WinHTTP, DPAPI)** — Native Microsoft Windows platform APIs.
