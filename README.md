# 3D Object Scanner & Visualizer

> Team CoDefine - Real World Object Scanning to 3D Model Conversion

Capture/Takes in real-world object images and turns it into an interactable 3D model. The web app scans an object either via a camera, uploaded photos or uploaded videos from multiple angles; the Node.js back-end then reconstructs it with a photogrammetry (COLMAP) + Gaussian splatting (Brush) pipeline; the custom renderer displays the final result.

---

## Overview

This project takes a set of photographs of a physical object and produces a 3D asset that can be viewed in a custom renderer. It is built as three loosely-coupled parts so the team can work on them in parallel:

- **Front-end (scanner):** a React web app (desktop and phone browsers) that captures overlapping photos of an object from many angles, or takes uploaded photos / videos. Early development targets small objects on a rotating stand (spinning-photo-booth style) for controlled, repeatable captures.
- **Back-end (API + reconstruction pipeline):** a Node.js / Express service with a versioned JSON API (`/api/v1`) and a SQLite database. It runs the captured images through COLMAP (structure-from-motion) to recover camera poses and a point cloud, then trains a Gaussian splat with Brush, and exports a renderable `.ply`. Small Python tools (`tools/`) handle frame extraction from videos.
- **Engine (renderer/visualizer):** a custom C++ 3D renderer that loads and displays the reconstructed asset, as a desktop editor and compiled to WebAssembly for the web app's viewer.

The end goal of the project is to have as many additional features/solve current problems that similar existing applications are having in the market.

## Tech stack

| Part | Stack |
| --- | --- |
| Scanner (front-end) | React 19 web app, built with Vite; Three.js viewer |
| Reconstruction | COLMAP _(external — see below)_, Brush (Gaussian splatting trainer); Python tools for frame extraction |
| API / orchestration | Node.js + Express, SQLite (`node:sqlite`); versioned API at `/api/v1` ([OpenAPI](packages/src/backend/openapi.yaml), [changelog](docs/api-changelog.md)) |
| Renderer (engine) | C++20, Qt 6 + OpenGL desktop editor (CMake); the splat renderer also compiles to WebAssembly / WebGL2 (Emscripten) |

## Documentation
- [Project wiki](https://github.com/ethanngyl/Gam300-350/wiki)
- [Architecture](docs/architecture.md): layers, diagram and every API route
- [Data schema](docs/data-schema.md): tables, naming, units and file formats
- [API changelog](docs/api-changelog.md): API versions, changes and database migrations
- [features.txt](features.txt): the full feature list, and README.txt for testing steps

## Prerequisites/How to Set up

Application Installations:
- Windows 10 or later (64-bit) for the engine and `start.bat`. The web app also runs on macOS and Linux (see How to Run)
- Node.js 22.13 or later (the current LTS with default installation settings is fine): https://nodejs.org/en. Older versions fail: the backend's database uses `node:sqlite` and the build uses Vite 8
- Visual Studio Community 2022/2026 with the **Desktop development with C++** workload (it includes the C++ CMake tools): https://visualstudio.microsoft.com/downloads/. Also needed to build Brush, even if you only run the web app
- Python 3.10 or later, with "Add python.exe to PATH" ticked (`start.bat` and `engine/run.bat` only look for Python on PATH): https://www.python.org/downloads/
- Git: https://git-scm.com/download/win

Hardware and first run:
- A GPU to train models (Brush renders with the GPU; there is no CPU-only build). An NVIDIA GPU is recommended: COLMAP is much faster with CUDA, and Docker GPU mode needs one
- Internet access on the first run, and several GB of free disk space (Qt, Emscripten SDK, Rust, COLMAP and Brush download once)

Installed automatically, no action needed: Rust (to build Brush), Qt, the Emscripten SDK, COLMAP, Brush, cloudflared.

Optional:
- NSIS (https://nsis.sourceforge.io), only for `engine/package.bat` to also build a Windows installer
- Docker Desktop (https://www.docker.com/products/docker-desktop/), only for Run with Docker
- macOS / Linux, to build the web viewer's WebAssembly renderer: cmake, git and python3 (`brew install cmake` / `sudo apt install cmake git python3`). On Linux, apt's Node.js is usually too old; use NodeSource (https://github.com/nodesource/distributions)

## How to Run
- Windows: Double click start.bat in the packages folder, any missing packages will be automatically installed by the script
- macOS (Apple Silicon): Open the terminal in the packages folder and enter "./start.sh"
- Ubuntu / Linux (x86_64): Open a terminal in the packages folder and enter "./start-linux.sh" (the first run installs COLMAP via apt, so it will ask for your sudo password)

## Run with Docker
Runs the web app + reconstruction backend (COLMAP, Brush, frame extractor) in a container, no Node/Python/tool installs needed. Requires Docker Desktop.
- Docker files live in the `docker/` folder. Open a terminal in the repo root
- Start: `docker compose -f docker/docker-compose.yml up -d --build`, then open http://localhost:5005
- Logs: `docker compose -f docker/docker-compose.yml logs -f app`
- Public link for teammates: `docker compose -f docker/docker-compose.yml --profile tunnel up -d`, the trycloudflare.com URL is printed in `docker compose -f docker/docker-compose.yml logs tunnel`
- Stop: `docker compose -f docker/docker-compose.yml down` (uploaded jobs and results are kept in a Docker volume)
- NVIDIA GPU: `docker compose -f docker/docker-compose.yml -f docker/docker-compose.gpu.yml up -d --build`
- Without an NVIDIA GPU (e.g. AMD cards) everything runs on the CPU and Brush training is very slow. Lower `TRAIN_ITERS` in docker/docker-compose.yml for quick tests
- The engine's desktop editor is not included (build it natively as below), but its renderer is: the image compiles it to WebAssembly for the web app's viewer

## Metrics dashboard
A separate website that charts how each model build went (phase timings, training iterations, splat counts, the machine and GPU used) and the engine's frame-rate recordings. It only reads metrics files, so the main web app and backend don't need to be running. It isn't part of the Docker setup.

To run it:
- Windows: double click `packages/start-metrics.bat`. It installs the npm packages if needed, builds the dashboard, starts its server and opens http://localhost:5010. Keep the window open while you use it
- Any OS: open a terminal in the `packages` folder and run `npm install` (first time only), then `npm run metrics:start`, and open http://localhost:5010
- For working on the dashboard itself: `npm run metrics:server` in one terminal and `npm run metrics:dev` in another, then open http://localhost:5174 (reloads as you edit)

Tabs:
- **Overview:** number of runs, median total and training time, iterations per second and splat counts, with charts over time and a per-phase breakdown of recent runs
- **Metrics:** every run in a sortable, searchable table; export it as CSV or JSON, or click a row for the full record
- **Hardware:** training speed and times per machine and GPU
- **Engine:** the desktop editor's metrics recordings (average and 1% low FPS, drops, frame times, splats), with a CSV download for each

Where the data comes from:
- Builds: every finished build writes `packages/src/backend/jobs/<id>/metrics.json` and a line in `packages/src/backend/jobs/metrics.jsonl`. These are committed to git, so teammates' builds show up after a pull
- Engine: turn on Edit > Developer Mode in the editor, then View > Record Metrics (Ctrl+Shift+R) to start, use the editor, and press Ctrl+Shift+R again to stop. The summary box's **Open Dashboard** button opens that recording in the Engine tab. Recordings are saved in `%APPDATA%/CoDefine/Codefine Engine/metrics/recordings` (the newest 50 are kept) and stay on that PC

Settings (environment variables): `METRICS_PORT` (default 5010), `METRICS_HOST` (default `127.0.0.1`, so only this PC can open it; set `0.0.0.0` to share it on the local network, but note the records name the machine and its hardware), `METRICS_JOBS_DIR` and `ENGINE_METRICS_DIR` to read from other folders. More detail: [packages/src/metrics-dashboard/README.md](packages/src/metrics-dashboard/README.md).

## How to Run Engine
- Go to the engine folder
- Double click run.bat to generate the build folder
- Click on the icon to reveal hidden folders
- Under the build folder double click on Codefine.sln
- Once you are in the solution, right click on codefine and set it as the start up project
- Start the debugger
- .ply files can be added into the engine/assets folder

## How to Package the Engine as a Desktop App
Builds a Release copy that runs on any Windows PC, with no Visual Studio, Qt or repo needed.
- Run engine/run.bat once first (downloads Qt and sets up the build folder)
- Run `powershell -ExecutionPolicy Bypass -File tools\get-tools.ps1` once from the repo root (`start.bat` also does this), so the package ships COLMAP and Brush and **Generate Model** works on the installed copy. Without them `package.bat` prints a warning, and the packaged app can view and edit models but not generate them
- Double click engine/package.bat
- engine/dist/Codefine.exe is the ready-to-run app; engine/build/Codefine-0.1.0-win64.zip is the same folder zipped for sharing
- With NSIS installed (https://nsis.sourceforge.io), package.bat also produces a Codefine-0.1.0-win64.exe installer with Start Menu and desktop shortcuts
- The sample splats add ~180 MB; configure with `-DCODEFINE_PACKAGE_SAMPLES=OFF` to leave them out

## Engine renderer in the web app
The web app's 3D viewer can render with the engine's own splat renderer (`engine/src/splat`, `engine/src/gfx`) compiled to WebAssembly, instead of the Three.js viewer.
- The start scripts (`start.bat`, `start.sh`, `start-linux.sh`) build it automatically. The first run downloads the Emscripten SDK into `engine/Library/emsdk` (a few hundred MB); later runs only rebuild what changed. Output goes to `engine/web/package/dist/`
- To build it on its own: double click `engine/build-web.bat` (Windows), or run `./engine/build-web.sh` (macOS / Linux, needs `git`, `python3` and `cmake`: `brew install cmake` / `sudo apt install cmake git python3`)
- Re-run it after changing anything in `engine/src/splat`, `engine/src/gfx` or `engine/web`. Docker builds it automatically
- In the viewer, switch between **Engine renderer** and **Three.js renderer** (bottom left), and between Gaussian / Point cloud (bottom right). If the engine hasn't been built, or the browser has no WebGL2, the Three.js viewer is used
- Controls: drag to orbit, right-drag or Shift-drag to pan, scroll or pinch to zoom, double-click to reset the view
- It ships as an npm package, **`@codefine/splat-renderer`** (`engine/web/package`: version, [CHANGELOG](engine/web/package/CHANGELOG.md), [README](engine/web/package/README.md) and a standalone example). The web app installs it (`"@codefine/splat-renderer": "file:../engine/web/package"` in `packages/package.json`) and uses it in `EngineSplatViewer.jsx`; `packages/vite.config.js` serves its `dist/` at `/engine/` and copies it into the build. After pulling this change, run `npm install` in `packages` once
- Web-specific code: `engine/web/` (entry point + CMake), `engine/web/package/` (the JavaScript API), and the `CODEFINE_GLES` blocks in `SplatRenderer.cpp` / `Shader.cpp` (WebGL2 has no geometry shaders, so Gaussian mode draws instanced quads there)

## How to use Engine
The engine opens as a dockable editor: **Scene** (left), **Inspector** (right), and **Assets / My Models / Console** tabs (bottom). Panels can be dragged, tabbed, floated or hidden from the Window menu; the layout is remembered between runs (Window > Reset Layout restores the default).
- Import a splat: double-click a .ply in the **Assets** panel, use File > Import Splat (Ctrl+O), drag .ply files onto the window, or pass them on the command line (`Codefine.exe model.ply`). Large files load in the background.
- Save and open scenes: File > Save Scene (Ctrl+S) / Save Scene As (Ctrl+Shift+S) writes every model, with its position, trim and visibility, to a `.gscene` file plus a `<name>_data` folder of the models' splats beside it (keep the two together when moving a scene). File > Open Scene (Ctrl+Shift+O), dropping a `.gscene` on the window, or `Codefine.exe MyScene.gscene` opens it again; File > New Scene (Ctrl+N) empties the scene.
- Save Scene (toolbar and File menu) shows a `*` while the scene has unsaved changes. File > Open Recent lists recently opened files.
- Generate a model: File > Generate Model (Ctrl+G) builds a splat from photos or a video on this PC with COLMAP and Brush, with no server or sign-in needed. Choose the detail level, frames per second for videos, "Remove the background first" and "Keep only the main object" (off by default). Models are saved to `Documents/Genesis Models` by default and can be imported into the scene when ready. Progress and Cancel Build are in the status bar.
- Select a model in the **Scene** panel; edit its name, position, rotation and scale in the **Inspector**. F2 renames, Backspace (Edit > Delete) removes it from the scene (the file is untouched), Ctrl+H hides / shows it.
- Camera: right-drag to orbit, left-drag to pan, scroll to zoom, Home to recenter. With the viewport focused, Q / W / E / R pick the Pan / Translate / Rotate / Scale gizmo, Arrow keys nudge the selected model, and Esc deselects.
- Undo / Redo (Ctrl+Z / Ctrl+Y) cover moves, rotations, scales, renames, crop box edits and splat removals. Deleting a whole model from the scene can't be undone and clears the undo history.
- Snap to Grid (Edit menu or Inspector) snaps gizmo moves to the grid lines; Reset Position puts the model back at the origin. View > Show Grid (Ctrl+Shift+G) toggles the reference grid.
- Crop box: Edit > Add Crop Box (Ctrl+B) puts a box around the selected model. Move / scale it with the gizmo, choose whether it removes what is outside or inside (Edit > Crop Box Removes Inside), or make it carry the splats inside along (Crop Box Moves Contents, Ctrl+Shift+B). Press Enter in the viewport to apply.
- Trim: removes faint splats, crops a percentage off each axis and drops splats in sparse regions. File > Trim Splats on Import trims models as they load; Edit > Trim Settings sets the defaults; the Inspector's Trim section sets each model's values, with Untrim to restore the original splats.
- Switch between Point Cloud and Gaussian Splat rendering from the toolbar (Ctrl+1 / Ctrl+2).
- Developer Mode (Edit > Developer Mode) shows the developer-only tools: View > Stats Overlay, View > Record Metrics (Ctrl+Shift+R), the selected splat count in the Inspector, and the **Stress Test** panel, which times loading, selecting, moving, trimming, deleting, undo / redo and exporting on a generated test model or the selected one.
- Export: File > Export (Ctrl+E), or right-click a model in the **Scene** panel, converts the selected model (or the whole scene) to another format. Trimming and position changes are included.
  - .glb (glTF), .obj, .ply: points, or a mesh with one coloured ellipsoid per splat, for Blender, Unity, Unreal, MeshLab, etc.
  - For Blender and Unity, export a **mesh**: .glb and .obj meshes carry their colours in a texture that both apply automatically (a .glb embeds it; an .obj writes a `.mtl` and `.png` next to it, so copy all three into the Unity project). Point exports only have vertex colours, which Unity can't show. Unity needs a glTF importer package such as glTFast for .glb.
  - .stl: mesh without colour, for 3D printing / CAD
  - Gaussian splat .ply or .splat: stays a splat, for Codefine and other splat viewers (view-dependent colour is not kept)
  - Mesh exports get large: raise "Min opacity" to drop faint haze splats, and use Low mesh detail for big scans
- Engine output (`std::cout`/`std::cerr` and Qt messages) appears in the **Console** panel. Help > Controls lists every shortcut.

## Signing in to the Engine
The engine uses the same accounts as the web app, so models made through the web app can be opened in the desktop editor.

To sign in:
1. Open the **My Models** tab on the bottom row and click **Sign In**
2. Change the server address to the server you want, if needed
3. Enter your account and password

More details:
- Start the backend first (`start.bat` / `start.sh` / Docker), then in the engine go to Account > Sign In, or click Sign In in the **My Models** tab
- Server is the web app's address, `http://localhost:5005` by default. Point it at the machine that processed the models: with `AUTH_MODE=client`, accounts are on the VM but each machine keeps its own models
- Signing in to another machine over plain `http://` sends your password unencrypted, so the engine asks before doing it. Use an `https://` address where there is one
- **My Models** lists your models; double-click a finished one (or select it and click Import) to download it and load it into the scene. Unchanged models load from a local copy instead of downloading again
- A normal account only sees the models it uploaded. An **admin** account sees every user's models, including old ones with no recorded owner. The backend enforces this, not the engine
- "Remember me" keeps you signed in for 7 days. Only the session is saved (in the engine's settings), never the password
- Sign Out deletes that account's downloaded models from the PC (`%APPDATA%/CoDefine/Codefine Engine/remote-models`), so the next person can't open them
- Local files are not affected: the **Assets** panel and File > Import still open any .ply on disk. Note the backend also copies every finished model into `engine/assets/samples`, so on the machine running the backend, the Assets panel shows every user's models
- Code: `engine/src/net/BackendClient` (sign-in, model list, downloads), `engine/src/ui/LoginDialog` and `engine/src/ui/RemoteModelsPanel`. The engine signs in with the same session cookie as the browser and calls the same `/api/v1` routes, so it needs no engine-specific backend routes

## Current Features
The full list is in [features.txt](features.txt). In short:
- Web app for desktop and phone browsers: camera capture (manual or auto-capture), photo uploads, a Photo Editor with photo quality checks, and a Frame Extractor for videos and GIFs (frames per second can be changed)
- Builds a downloadable Gaussian splat `.ply` from photos or videos (COLMAP + Brush), with optional background removal and "Keep only the main object"
- Media Library, Model Viewer (engine WebAssembly renderer or Three.js) and Scene Builder; scenes are saved to the account
- Accounts shared by the web app and the desktop engine: users only see, rename and delete their own models; admins can access all of them. Sign in with email and password or "Continue with Google"; new passwords need 8+ characters, an uppercase letter and a special character; "Forgot password?" emails a reset code
- Offline notice: the web app says when the browser loses its connection, and "Back online." when it returns
- Desktop engine: import, arrange, crop, trim and export splats, save scenes, generate models locally, and open models from the web account

## Current Issues
-  The model used for training is taxing and requires a strong GPU, the model training is reliant on a CUDA GPU meaning the host system will always need to remain online, other options are being explored at the moment.
-  Model training is not available on the deployed VM, because the VM has no GPU. To build models, run the backend on a machine with an NVIDIA GPU (see the Docker setup above).
-  The frame extractor can extract images but the quality and kind of images captured might not be compatible with colmap's requirements.

## Performance budget

Targets the product must meet, how each is measured, and the latest numbers.

| Area | Target | How to measure |
| --- | --- | --- |
| Engine desktop editor (no backend needed) | **60 FPS** with the largest sample model (`fox.ply`, 304,526 splats), Gaussian mode | FPS readout in the status bar, or View > Stats Overlay (`engine/src/ui/Viewport.cpp`). For a measured average: View > Record Metrics (Ctrl+Shift+R), orbit, stop (both need Edit > Developer Mode on); the summary shows average / 1% low FPS and drops, and the metrics dashboard's Engine tab (`packages/start-metrics.bat`) charts it |
| Web viewer, desktop browser (model already downloaded, so rendering doesn't wait on the backend) | **60 FPS** while orbiting the same model | Chrome DevTools (F12) > ⋮ > More tools > Rendering > tick "Frame Rendering Stats", on `#/model/sample-fox` |
| Web viewer, phone browser | **30 FPS** while orbiting | Same, with remote debugging (chrome://inspect) |
| API, JSON routes | **p95 ≤ 200 ms** | `npm run perf` (in packages); live: `GET /api/v1/metrics/performance` (admins) |
| API, sign-in | **p95 ≤ 500 ms** (password hashing is slow on purpose) | `npm run perf` |
| Model download (largest sample, ~72 MB) | **p95 ≤ 3 s** on the machine running the backend | `npm run perf` |
| Website load | **FCP ≤ 1.8 s, load ≤ 3 s** from the deployed VM | Browsers report it on every load (`pageLoadTiming.js`), shown under "page" in `GET /api/v1/metrics/performance` |

### Latest measurements

API, `npm run perf` on 2026-11-07 (AMD Ryzen 7 7435HS, Node 24, local backend on temporary data, one request at a time). All within budget:

| Route | p50 | p95 | Budget (p95) |
| --- | --- | --- | --- |
| `GET /api/v1/catalog` | 0.9 ms | 1.6 ms | 200 ms |
| `GET /api/v1/auth/me` | 0.9 ms | 1.5 ms | 200 ms |
| `GET /api/v1/jobs` (34 jobs) | 9.4 ms | 11.1 ms | 200 ms |
| `GET /api/v1/jobs/:id` | 0.7 ms | 1.1 ms | 200 ms |
| `GET /api/v1/scenes` | 0.7 ms | 1.0 ms | 200 ms |
| `POST /api/v1/auth/login` | 48 ms | 52 ms | 500 ms |
| `GET .../result.ply` (fox, ~72 MB) | 220 ms | 267 ms | 3000 ms |

Website load, local backend, Chrome (same machine): first byte 9 ms, DOM ready 96 ms, fully loaded 113 ms, 1.3 MB transferred.

Web viewer, desktop (same laptop, Chrome, `fox.ply` 304,526 splats, engine renderer, orbiting): above 60 FPS throughout, up to 140 FPS (the display refresh rate). Within budget.

Engine desktop editor (same laptop, 2026-11-08): about 130 FPS at the lowest, 160 FPS at the highest. Within budget (60 FPS).

Deployed VM, last 24 h (`GET /api/v1/metrics/performance?window=24h`, admins; live numbers there):

| Metric | p95 | Budget | Result |
| --- | --- | --- | --- |
| Website first contentful paint (FCP) | 2.0 s | 1.8 s | **Over budget** |
| Website fully loaded | 2.5 s | 3 s | Within budget |
| API, slowest JSON route | 116.2 ms | 200 ms | Within budget |
| API, sign-in | 200 ms | 500 ms | Within budget |

FCP on the VM is 0.2 s over budget. Cause and plan: still to record.

Web viewer, phone (2026-11-08, Chrome, `fox.ply` 304,526 splats, engine renderer, orbiting; measured with an on-page frame counter): 87 FPS at the lowest, 90 FPS at the highest (the display refresh rate). Within budget (30 FPS).

The local numbers above are the server's own speed; over the network to the VM, the model download depends mostly on bandwidth (72 MB takes about 6 s at 100 Mbit/s). If a target is missed, record the real cause (device GPU, network, splat count) and the plan here.

### Many users at once

How we test that the app stays up and correct with many users at the same time:

- **`npm test` (every push, in CI):** `concurrency.test.js` runs 30 users through a whole visit at the same moment (sign up, account, catalog, jobs, create / list / edit / read / delete a scene, feedback, sign out), each from their own IP address. It checks there are no failed requests and no 5xx, each user only ever sees their own scene, the database totals add up (30 accounts, 30 feedback, 0 scenes left), 25 simultaneous edits of one scene all succeed without deadlocking, 8 photo uploads (builds) and 4 rejected ones sent at once while 10 users browse all get the right answer, every build leaves the queue, the rejected uploads leave no folder behind, and the server still answers within 1 s afterwards. Every test has a time limit, so a freeze fails instead of hanging.
- **`npm run load` (in packages):** the same visit for `LOAD_USERS` users at once (default 100) over `LOAD_ROUNDS` rounds (default 3), with p50 / p95 per route under that load. Exits with 1 on any failure.

### Stress tests

The stress tests (in packages; `stress-test.js`) push past normal use. Like the load test, each one starts the real backend on temporary data, set up like the VM: the real rate limits, `UV_THREADPOOL_SIZE=16`, and every simulated user is a new account from their own address. "Light routes" means every route of a visit except sign-up and sign-in, which are slow on purpose (password hashing). `STRESS_P95_MS` (default 1000 ms) is the point where the site feels broken. The 200 ms budget is for normal use.

- **`npm run stress:ramp`: where does it break?**
  - **What it does:** more and more users at once, one visit each (`STRESS_STEPS`, default `50,100,200,400,800`). It stops at the first step with a failed request, a 5xx, or light routes' p95 over `STRESS_P95_MS`.
  - **What it reports:**
    - requests per second and p95 per step;
    - the most users within the 200 ms budget;
    - the most users under the limit;
    - the breaking point.
  - **Pass:** reaching a breaking point is the result, so the run fails only if the server stops answering.
- **`npm run stress:heavy`: do builds, model downloads and sign-ins slow everyone else down?**
  - **What it does:** users browse throughout (`STRESS_LANES`, default 20). After a baseline (`STRESS_BASELINE_SEC`, default 10), all of these start at once:
    - `STRESS_DOWNLOADS` (20) full downloads of the fox model;
    - `STRESS_UPLOADS` (10) uploads of 50 photos each;
    - 5 uploads with too few photos;
    - 50 sign-ins.
  - **Pass:**
    - every request gets the right answer;
    - every download is complete;
    - every build leaves the queue within 2 minutes;
    - rejected uploads leave no folder behind;
    - there's no 5xx;
    - browsing p95 during the heavy work stays under `STRESS_P95_MS`.

    Test machines have no COLMAP, so each build fails at its first step. This tests the upload path and the queue, not a real build's GPU load.
- **`npm run stress:soak`: do memory or speed drift over time?**
  - **What it does:** `STRESS_LANES` (default 10) users browse, with `STRESS_PAUSE_MS` (2000) between visits, for `STRESS_MINUTES` (30). Each minute it prints a row with the server's memory, requests, light p95 and failures.
  - **Pass:**
    - no failures;
    - memory at the end (last 3 minutes) stays under `STRESS_MAX_GROWTH` (1.5) times its size after warm-up (minutes 3–5);
    - light p95 over the last 3 minutes stays under `STRESS_P95_MS`.

    Some memory growth is expected, because every visit adds an account. The per-minute table is the evidence.

None of these are in `npm test`, because they take minutes. Run them on mains power with other programs closed: the load is generated on the same machine, so its numbers are lower than what a separate VM could handle.

Latest stress results: 24/11/2026, ASUS Laptop NVIDIA GeForce RTX 4060 Laptop GPU (8 GB).
- Ramp can have up to 100 users at once within a 200ms budget, up to 400 users under 1s, and up to 800 users on this laptop. 
- Heavy browsing p95 went from 20 to 89ms while 20 fox models were downloaded, each download completed at 7s, sign in p95 is 337ms. 
- Soak: memory 88 → 119 MB, a full cleanup back to 89 MB at minute 37, 0 failures.

Latest `npm run load` (2026-11-08, same laptop, 100 users at once x 3 rounds = 3,600 requests): **0 failed requests, 0 server errors**, about 690 requests/s, server answering in 1 ms afterwards. Under that load the light routes (catalog, jobs, scenes, feedback) stay at p95 45-240 ms.

Cause and plan: sign-up and sign-in are the slow part under a burst (p95 about 0.9 s with 100 sign-ups in the same second), and requests right behind them wait too. Password hashing (scrypt) is asynchronous but runs on the Node.js worker thread pool, which has 4 threads by default, so 100 sign-ups queue there. Measured with `UV_THREADPOOL_SIZE=16`: sign-up p95 858 -> 470 ms, `GET /auth/me` p95 791 -> 321 ms, throughput +31%. Fix: `UV_THREADPOOL_SIZE=16` is set on the VM (pm2, since 2026-11-08) and in the Docker image. To set it on another machine: `UV_THREADPOOL_SIZE=16 pm2 restart server --update-env`, then `pm2 save`.

## Team

Team Codefine GAM300-350

| Name | Role |
| --- | --- |
| Ethan Ng | Tech/Team Lead |
| Gerard | Design |
| Clement Ang | Engine Champion |
| Xiong Yang | Gaussian/Colmap |
| Bryan Lim | Frontend |
| Gabriel | Backend |