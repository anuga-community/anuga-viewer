# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What This Is

ANUGA Viewer is a C++ OpenSceneGraph (OSG) application for visualizing ANUGA shallow water simulation output files (`.sww`). SWW files are NetCDF-format files containing bedslope geometry and water stage data at each timestep.

## Dependencies

- **OpenSceneGraph** (`libopenscenegraph-dev`) — 3D scene graph and rendering
- **NetCDF** (`libnetcdf-dev`) — reading SWW file format
- **GDAL** (`libgdal-dev`) — georeferenced texture mapping
- **CppUnit** (`libcppunit-dev`) — unit testing (optional)

## Build Commands

```bash
# Build both swwreader library and viewer binary
make

# Install the swwreader shared library to /usr/local/lib (requires sudo)
sudo make install

# Run tests
make test

# Clean build artifacts
make clean
```

The binary is output to `bin/anuga_viewer`. The swwreader shared library is output to `bin/libswwreader.so` (Linux) or `bin/libswwreader.dylib` (macOS), then moved to `/usr/local/lib` on `make install`.

> If the build fails with missing includes, deactivate any active conda environment first — conda can shadow system include paths.

## Environment Setup

After building and installing, add to `~/.bashrc`:

```bash
export SWOLLEN_BINDIR=/path/to/anuga-viewer/bin
export PATH=$PATH:$SWOLLEN_BINDIR
```

`SWOLLEN_BINDIR` is used at runtime to locate resource files (fonts, sky texture).

## Running

```bash
anuga_viewer data/cairns.sww
anuga_viewer -texture images/bedslope.jpg data/cairns.sww
anuga_viewer -scale 1.5 -tps 20 data/laminar.sww
anuga_viewer -help
```

## Architecture

The codebase has two separately compiled components:

### `swwreader/` — Shared Library

`SWWReader` (`include/swwreader.h`) is the core data layer. It opens an SWW file via NetCDF, reads bedslope geometry (x/y/z vertices, triangle indices) and per-timestep stage/momentum arrays into OSG array types. Key methods:

- `loadBedslopeVertexArray(index)` — loads bedslope z-heights at a given timestep (static or animated)
- `loadStageVertexArray(index)` — loads water surface heights and computes per-vertex colors/normals
- `getTimeSeries(polyIndex, type, data)` — extracts stage or momentum timeseries for a clicked polygon
- `refresh()` — reloads file if it has changed on disk (`FileChangedCheck`)
- `epsgToUTM(epsg, zone, south, crsName)` — static; maps an EPSG code to a UTM zone/hemisphere. Shared with the viewer's `-epsg` option so both accept the same set of codes.

On load, the reader resolves the projection from the SWW global attributes. It prefers the `epsg` attribute (accepted as an integer or as `"EPSG:nnnn"` text) because that pins down the hemisphere as well as the zone, and because ANUGA only back-fills `zone` for WGS 84 UTM codes — a GDA2020 / MGA file carries `epsg = 7856` with `zone = -1`. Failing that it falls back to `zone` plus `hemisphere`, or to the sign of `false_northing` when `hemisphere` is absent (older files). The result drives map tile fetching; `getUTMZone()` returns -1 when nothing resolves.

`filechangedcheck.cpp` provides file-modification monitoring.

### `viewer/` — Main Executable

The OSG scene graph hierarchy built in `main.cpp`:

```
rootnode (Group)
  ├── AnugaHUD (text overlay / timeseries graph)
  ├── DirectionalLight
  ├── sky_switch (Switch → Skybox sphere)
  └── model (PositionAttitudeTransform — applies vertical scale)
        ├── BedSlope (terrain geometry)
        ├── WaterSurface (animated water mesh)
        └── grid_switch (Switch → Axes/colorbar)
```

Key viewer classes:

- **`BedSlope`** / **`WaterSurface`** — OSG geometry nodes; call `update()` each frame; dirty-check their own state before uploading new geometry
- **`KeyboardEventHandler`** — OSG event handler; tracks timestep, wireframe mode, recording/playback state, grid mode, and shift+click polygon picking
- **`FlowOverlay`** — velocity arrows / streamlines (key `u`), a child of `model`; rebuilt from `SWWReader::getFlowSamples()` when the timestep, style or spacing changes, so it must update AFTER `WaterSurface` has loaded the frame. Spacing is in SCREEN pixels: `main.cpp` reports the camera each frame (`setView`: focus point, model units per pixel, half-extent) and the grid covers only the view, rebuilt when the zoom changes >15% or the view moves >1/4. `buildGrid` gives each cell the wet triangles whose AREA covers its centre (point-in-triangle, plus the centre's own cell), so a grid finer than the mesh has no holes and nothing spills into an Interior Hole. The streamline field cell is never finer than 0.7x the median triangle in view (`meshSpacing()`) while line spacing stays in screen pixels, and arrows zoomed in past the mesh are sampled bilinearly from that field. The view's focus is where the line of sight meets the BED (`LineSegmentIntersector` on the bedslope, in its own unscaled coordinates): measuring to the model's mid-height plane made units-per-pixel 50x too small at close zoom and the overlay vanished. `n` steps through a fixed ladder (16, 24, 36, 48, 64, 96 px) and wraps; `N` goes back. Lines sit on the HIGHEST water in each grid cell (+5 cm): the mean put them under the drawn surface. Note OSG's `WindowSizeHandler` owns `f`, which is why the key is `u`.
- **Flow hydrograph** — `SWWReader::getFlowThroughLine()` mirrors anuga_core's `get_flow_through_cross_section()` exactly: right-hand normal `(dy, -dx)`, VERTEX momentum averaged over each crossed triangle (not centroid), times the length of line inside it. Agrees to ~1e-6 of the peak on Test Catchment and Towradgi when both get the same coordinates; anuga_core's own result shifts by ~0.1% when its endpoints move ~10 µm (float32 input), so compare with identical float64 coordinates. Ctrl+Alt+click (`KeyboardEventHandler::pickPoint`, the local hit point = model coordinates) feeds `addHydroPoint` in `main.cpp`; a colour-mode change must not overwrite the line's graph (`hydroShown`).
- **Sections** — `SWWReader::getSection()` shares `lineSpans()` (segment-in-triangle clipping) with the hydrograph; two samples per crossed triangle (entry and exit, barycentric from the VERTEX values), sorted along the line with the triangle being left before the one entered, and a NaN sample wherever the line is off the mesh. Stage (and the bed, when `_elevationAnimated`) is read for every timestep once (`readNodeSeries()`: column reads for few vertices, whole frames for many), so animating only re-indexes. Ctrl+Shift+click feeds `addSectionPoint` in `main.cpp`; the graph is `LineGraph::setUpProfile()` via `HeadsUpDisplay::setProfileData()`, sharing the panel with the time series and hydrograph, so drawing one line clears the other.
- **`AnugaHUD`** / **`LineGraph`** — HUD overlay built with osgText; `LineGraph` renders the timeseries popup on shift+click
- **`State`** / **`StateList`** — serializable camera/settings snapshots recorded to `.swm` macro files for movie export
- **`CustomArgumentParser`** — wraps `osg::ArgumentParser`; detects `.swm` vs `.sww` input
- **`CustomViewer`** — thin subclass of `osgViewer::CompositeViewer`; adds grid/axes switching

The main loop drives timestep advance (real-time or playback), recording, and per-frame OSG `viewer.frame()`.

### `tests/`

CppUnit tests for `SWWReader` (`swwreadertest.cpp`) and `FileChangedCheck` (`touchedfiletest.cpp`). Run with `make test` from the top-level or `tests/` directory. The test binary is `tests/tests`.

### ParaView and the web viewer

The ParaView reader and the trame browser viewer that were in `paraview/` now live in https://github.com/anuga-community/anuga_paraview, with their history.

## Key Command-Line Parameters

| Parameter | Description |
|-----------|-------------|
| `-texture <file>` | Apply image/GDAL texture to bedslope (overrides auto tile fetch) |
| `-maptiles osm\|satellite\|none` | Map tile source when SWW has UTM zone (default: `osm`) |
| `--epsg <code>` | Override/supply UTM zone, taking precedence over the SWW's own `epsg`/`zone` attributes. WGS 84 UTM `32601`-`32660`/`32701`-`32760`, GDA2020 MGA `7846`-`7859`, GDA94 MGA `28348`-`28358`, AGD84 AMG `20348`-`20358`, AGD66 AMG `20248`-`20258` (e.g. `32755` = zone 55S, `7856` = MGA zone 56) |
| `-scale <float>` | Initial vertical exaggeration factor (default: 1.0) |
| `-tps <float>` | Timesteps per second (default: 10) |
| `-wetdepth <float>` | Depth (m) below which water fades transparent (rain-on-grid) |
| `-hmin`/`-hmax` | Water depth colour scale limits (metres) |
| `-speedmax <float>` | Speed colour scale maximum (m/s) |
| `-momentummax <float>` | Momentum colour scale maximum (m²/s) |
| `-alphamin`/`-alphamax` | Water transparency limits |
| `-lightpos x,y,z` | Directional light position |
| `-nosky` | Disable skybox |
| `-force` | Load even if the file looks too large for free memory |
| `-flow arrows\|streamlines` | Start with the velocity overlay shown (key `u`) |
| `-flowspacing <px>` | Screen pixels between arrows (default 36, streamlines half; keys `n`/`N`) |
| `-hydroline x0,y0,x1,y1` | Flow hydrograph across this line at start-up, in the .sww's own x/y |
| `-sectionline x0,y0,x1,y1[,...]` | Section along this line at start-up, in the .sww's own x/y |
| `-transparent` | Transparent background: no sky, zero-alpha clear colour, screenshots written as PNG with alpha. Toggle at runtime with `B`. |
| `-window <W>x<H>` | Window size in pixels (default: 3/4 of the screen); also the `-movie` frame size |
| `-movie <dir>` | Export frames to directory (with `.swm` input) |
| `-- screen <n>` | Select display screen (OSG standard) |

## In-App Keyboard Shortcuts

| Key | Action |
|-----|--------|
| Space | Pause/resume |
| `v` / `V` | Cycle water colour mode forward/backward: blue / stage / depth / speed / momentum / max depth / max speed / max momentum / max stage |
| `[` / `]` | Decrease/increase colour scale right endpoint |
| `{` / `}` | Decrease/increase colour scale left endpoint (stage modes) |
| `,` / `.` | Pan colour scale range left/right (stage modes) |
| `a` / `A` | Decrease/increase shallow-water transparency threshold (wetdepth) |
| `z` / `Z` | Decrease/increase vertical exaggeration by factor of 1.5 |
| `w` | Cycle wireframe mode (off / water / bed / both) |
| `g` | Cycle grid/colorbar overlay |
| `i` | Cycle HUD: full → minimal (title + time only) → off |
| `u` | Cycle velocity overlay: off / arrows / streamlines |
| `n` / `N` | Fewer / more arrows or streamlines |
| `l` | Toggle lighting |
| `t` | Cycle view mode: landscape → colour (osm) → colour |
| `b` | Toggle backface culling |
| `B` | Toggle transparent background (screenshots switch between `.jpg` and `.png`) |
| `c` | Toggle steep-triangle culling |
| `x` | Reset camera to default position |
| `r` | Reset animation to timestep 0 |
| `1` | Start/stop recording camera path |
| `2` | Play/stop recorded macro |
| `3` | Save macro as `movie.swm` |
| `O` | Screenshot |
| Shift+LMB | Show timeseries for clicked polygon |
| Ctrl+Alt+LMB ×2 | Flow hydrograph across the line between the two points |
| Ctrl+Shift+LMB | Add a section point (ground, water now and peak along the line) |
| Escape | Quit |
