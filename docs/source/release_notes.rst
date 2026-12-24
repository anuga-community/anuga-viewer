Release Notes
=============


Unreleased
----------

Bug Fixes
~~~~~~~~~

- A section or hydrograph point can be placed in an interior hole.  A
  Ctrl+Shift+click or Ctrl+Alt+click where no mesh is drawn (a hole, or a gap
  in the mesh) used to be ignored, so a line between two closely spaced holes
  (kerb-inlet pits, say) could not be drawn.  The point now snaps to the
  nearest point of the mesh, the hole's edge, at the ground level there.  A
  click outside the model's extent (the sky) still places nothing.


v0.8.0 — 2026-12-05
---------------------

New Features
~~~~~~~~~~~~

**Velocity arrows and streamlines** (``u`` key, ``-flow``)
  ``u`` cycles an overlay on the water: off, velocity arrows, streamlines.
  The flow is averaged onto a regular grid over the part of the mesh in view;
  arrows are drawn one per wet cell, and streamlines are traced through the
  same field and kept evenly spaced.  Spacing is in screen pixels and follows
  the zoom, so a long narrow model (a road) gets as many across its width as a
  square one; water deeper than 1 mm counts as wet.  ``n`` steps through six
  spacings and loops round back to the default, ``N`` the other way
  (``-flowspacing``).  Zoomed in past the mesh, the field is taken from the
  triangles under each point, so lines and arrows still fill the water.
  A recorded camera path (``1``/``3``) keeps the imagery, velocity overlay and
  spacing per frame, so a ``-movie`` export shows them; older ``.swm`` files
  still play.
  Arrow length is linear in speed against the 95th percentile of the run's
  peak speed, so arrows compare between frames, with a minimum length so slow
  water still shows its direction.  Colours run from white (slow) through cyan
  and green to yellow (fast).  The overlay reads the data the water is drawn
  from (vertex or centroid, key ``q``) and follows the animation.

**Flow hydrograph across a line** (Ctrl+Alt+click twice, ``-hydroline``)
  Ctrl+Alt+click two points to plot the flow through the line between them over
  the whole run, in m³/s or L/s.  Computed as anuga_core's
  ``get_flow_through_cross_section()`` does, and checked against it: six
  lines on two real models agree to within a few millionths of the peak.
  Positive is left to right looking along the line.  The series is printed
  to the terminal as CSV.

**Cross and long sections** (Ctrl+Shift+click, ``-sectionline``)
  Ctrl+Shift+click points along a line to graph the ground, the water at the
  time on screen and the peak water over the run along it.  The water moves
  with the animation, and the ground follows a bed that changes.  Levels are
  interpolated inside each triangle from its vertices; checked against values
  computed independently from the .sww to within float precision.  Printed to
  the terminal as CSV.

Bug Fixes
~~~~~~~~~

- Large meshes no longer exhaust the machine's memory.  Stepping through frames
  used to build a new display list per frame faster than the old ones were
  released: GPU memory grew by about 180 MB/s on a 4M-triangle mesh, and on an
  integrated GPU that comes out of system RAM until the desktop locks up.  The
  mesh now uses vertex buffers, updated in place, so GPU memory stays flat.
- Peak process memory is about 25% lower: triangle connectivity is stored
  compactly, and bedslope normals and centroids are built only on request.
- Before loading, the viewer estimates the memory a file needs and refuses if
  that is more than is available (Linux).  Use ``-force`` to load it anyway.
  The ``q`` key skips faceted mode when there isn't enough memory for it.
- The colorbar is the right way up.  It was drawn blue at the top and red at
  the bottom, the opposite of the colours on the water.  Its labels, which
  were fixed at 0.0 and > 2.0, now show the quantity, unit and range of the
  current colour mode and follow changes to the scale.  The bar is hidden in
  flat-blue mode, where no colour scale is in use.

Build
~~~~~

- The macOS DMG is built on macOS 15, so it runs on macOS 15 and later.
- The ParaView reader for ``.sww`` files lives in its own repository,
  https://github.com/anuga-community/anuga_paraview.


v0.7.1 — 2026-10-18
---------------------

New Features
~~~~~~~~~~~~

**Window size** (``-window <W>x<H>``)

  Sets the window size in pixels, and with it the size of ``-movie`` frames.
  Without it the window is 3/4 of the screen, as before.

Bug Fixes
~~~~~~~~~

- The default window size is now measured on the screen named by ``DISPLAY``.
  It was always measured on display ``:0``, so under a virtual X server such
  as Xvfb the window was sized for a different screen and opened partly
  off-screen.
- ``.swm`` macros no longer tie playback to the absolute path of the ``.sww``.
  A ``.sww`` beneath the directory the macro is saved in is stored relative to
  the macro, relative paths are resolved against the macro's directory rather
  than the current one, and failing that the ``.sww`` is looked for by name
  next to the macro.  Saving again during playback now writes the original
  arguments instead of reading past the end of an empty list.

Build
~~~~~

- The Windows installer is now built in the MSYS2 UCRT64 environment.  MSYS2
  no longer packages OpenSceneGraph for MINGW64, which had broken the Windows
  build.


v0.7.0 — 2026-08-20
---------------------

New Features
~~~~~~~~~~~~

**Transparent background** (``-transparent``, ``B`` key)

  Switches the skybox off, sets a zero-alpha clear colour, and writes
  screenshots as PNG carrying a real alpha channel.  The ``B`` key toggles it
  at runtime; the HUD gains a ``(B) background`` row showing the current mode
  and the extension the next screenshot will take.

  Previously a screenshot came out on the dark skybox and had to be keyed out
  afterwards, which is lossy: the sky is a navy gradient rather than flat
  black, the model's own shadowed mounds are just as dark and are eaten where
  they touch the image border, and the counters of glyphs like ``0`` are
  enclosed sky that no flood fill reaches.

  Note that semi-transparent water stays semi-transparent — alpha around 214
  across the surface — because there is no longer a sky behind it to blend
  with.  Composited onto a light background the water reads lighter than it
  does on screen.  That is self-consistent, but it is a change in appearance
  rather than only of backdrop.

**Projection from the SWW file**

  The projection is now resolved from the SWW's own ``epsg`` attribute when it
  has one, so files that carry their projection no longer need it supplied by
  hand.  ``-epsg`` additionally accepts Australian MGA/AMG codes (28348-28358,
  20348-20358).

Bug Fixes
~~~~~~~~~

**Map texture lost when tiles cannot be fetched**

  An unreachable tile server caused the existing map texture to be discarded,
  leaving the model untextured.  A good texture is now kept, so offline use
  degrades gracefully.

Changes
~~~~~~~

**Build artefacts ignored**

  Dependency files and AppImage build output are no longer tracked.


v0.6.1 — 2026-06-16
---------------------

Bug Fixes
~~~~~~~~~

**Crash loading SWW files with animated elevation**

  SWW files whose elevation varies in time store ``elevation_c`` as a 2-D
  record variable (``number_of_timesteps`` x ``number_of_volumes``).  The
  reader loaded the *entire* variable into a buffer sized for a single
  timestep, overflowing the heap by tens of megabytes.  The corruption
  surfaced as a ``SIGBUS`` deep inside NetCDF while scanning timesteps, so
  large time-varying models (e.g. the Towradgi historic flood) could not be
  opened.  Only the first elevation record is now read.

**Embedded bedslope texture attribute**

  The optional ``texture`` global attribute was read after the NetCDF file
  had already been closed (so it never loaded), and into an undersized string
  buffer.  The read now happens before the file is closed and uses a correctly
  sized buffer.

Changes
~~~~~~~

**Finer wet-depth threshold steps** (``a``/``A`` keys)

  The shallow-water transparency threshold now steps through a 1-5-10 ladder
  starting at 1 mm — ``off`` -> ``0.001`` -> ``0.005`` -> ``0.01`` ->
  ``0.05`` -> ``0.1`` -> ... — instead of starting at 0.05 m, giving finer
  control over rain-on-grid and thin-film visualisation.


v0.6.0 — 2026-06-04
---------------------

New Features
~~~~~~~~~~~~

**Centroid data modes** (``q`` key)

  For SWW files produced with ANUGA's centroid-output operators (variables
  ending in ``_c``), press ``q`` to cycle through three data-source modes:

  ============= =====================================================================
  Mode          Description
  ============= =====================================================================
  ``vertex``    Interpolated per-vertex values (default; smooth shading)
  ``centroid``  Per-centroid values smoothly shaded (removes interpolation artefacts)
  ``faceted``   Flat per-triangle colour from centroid value; per-face normals
  ============= =====================================================================

  In **faceted** mode the geometry is fully deindexed so each triangle carries
  its own colour and lighting normal, giving an unambiguous flat-shaded view of
  the raw simulation data with no blending across triangle boundaries.

  The ``(q) data`` HUD item shows the current mode.  The key is only active
  when centroid data is present in the SWW file; otherwise it has no effect.

**Custom help panel** (``h`` key)

  Press ``h`` to toggle a two-column key-binding reference panel directly on
  the HUD canvas.  The panel lists all keyboard shortcuts with white text on a
  transparent background so the 3D scene remains visible.  The built-in OSG
  help handler (which printed hundreds of internal options) has been removed.

**Frame rate cap** (``-fps``, default 30)

  The render loop is now capped at 30 frames per second by default.  This
  reduces X11 display bandwidth from 100+ MB/s to ~40 MB/s when running over
  an X server (e.g. on WSL2), with no perceptible change in visual smoothness
  at typical animation speeds.  Override with ``-fps <n>`` on the command line.

**HUD redesign**

  The information overlay has been restructured for clarity:

  - All nine status items are now in a single left-hand column directly under
    the ``ANUGA Viewer`` title, in priority order:
    ``(t) mode``, ``(v/V) colour``, ``(q) data``, ``(z/Z) vscale``,
    ``(a/A) wetdepth``, ``(w) wireframe``, ``(g) grid``, ``(c) culling``,
    ``(1) recorder``
  - Labels now lead with the key binding — ``(v/V) colour`` instead of
    ``colour (v/V)`` — so the shortcut is visible at a glance.
  - British spelling ``colour`` used throughout.

Bug Fixes
~~~~~~~~~

- **Timeseries plot overlapping HUD** — the timeseries popup was positioned
  too high, covering the ``grid`` and ``recorder`` status items.  It is now
  anchored so its bottom edge sits just above the filename row.

- **Help text** — "clicked polygon" corrected to "clicked point" in the
  help panel and ``-h`` output.


v0.5.6 — 2026-06-03
---------------------

New Features
~~~~~~~~~~~~

**Shallow-water transparency for rain-on-grid** (``-wetdepth``, ``a`` / ``A``)

  A new ``-wetdepth <float>`` option fades out very shallow water so that
  near-dry cells do not clutter the view in rain-on-grid simulations.
  Triangles with depth below the threshold fade linearly from fully
  transparent (dry) to the minimum opacity (``-alphamin``).

  Adjust the threshold interactively with ``a`` (decrease) / ``A`` (increase),
  stepping through ``{1, 2, 5} × 10ⁿ`` values (0.05 → 0.1 → 0.2 → …).
  Set to 0 (``a`` from 0.05) to return to the standard opacity ramp.

**UTM georeferencing override** (``--epsg``)

  Pass ``--epsg <EPSG-code>`` to supply or correct the UTM zone used for
  automatic map tile fetching.  Useful when the zone embedded in the SWW
  file is missing or records the wrong hemisphere::

     anuga_viewer --epsg 32755 simulation.sww   # force UTM zone 55 South

  Standard UTM EPSG codes are accepted: 32601–32660 (north), 32701–32760
  (south).

**Redesigned information HUD**

  Status items are now spread across the side margins instead of stacking
  in the centre-bottom, leaving the terrain view unobstructed:

  - Left edge: ``wireframe (w)``, ``culling (c)``, ``color (v/V)``, ``wetdepth (a/A)``
  - Right edge (right-aligned): ``recorder (1)``, ``grid (g)``, ``vscale (z/Z)``, ``mode (t)``
  - Bottom: filename (dedicated row, free to stretch)
  - Top corners: ``ANUGA Viewer`` title and simulation time

  Each label now shows the key that controls it (e.g. ``color (v/V)``), so
  the HUD doubles as a quick reference.

  The ``i`` key cycles through three states: **full** → **minimal**
  (title + time only) → **off** → full.  Minimal mode is useful for
  screenshots and presentations.

Bug Fixes
~~~~~~~~~

- **Satellite texture black when ``--epsg`` corrects the hemisphere** — the
  stitched ``_satellite.jpg`` cached from a previous run (built from wrong-zone
  tiles) was silently reused.  The UTM zone is now embedded in the output
  filename (e.g. ``_z55S_satellite.jpg``) so each zone gets its own cached
  texture and stale files are never picked up.

- **``a`` key stuck at 0.1** — pressing ``a`` to decrease the wetdepth
  threshold from 0.1 returned 0.1 unchanged because ``nicePrev(0.1)`` clamps
  at its floor.  The 0.1 → 0.05 step is now handled explicitly.

- **Redundant georef sidecar** — OSM and satellite textures cover the same
  UTM extent so their ``.georef`` files were always identical.  Both now share
  a single ``_z55S.georef`` file.


v0.5.5 — 2026-06-01
---------------------

New Features
~~~~~~~~~~~~

**GDAL-free map tile fetching via libcurl**

  Map tiles (OSM and ESRI satellite) are now fetched with libcurl and
  pure inverse Transverse Mercator mathematics — no GDAL required.
  This removes ~150 MB of transitive dependencies and shrinks the
  AppImage from 65 MB to 14 MB and the Windows installer by ~25 MB.

  GDAL can still be enabled for ``-texture GeoTIFF`` georeferencing by
  building with ``make GDAL_LIBS="$(gdal-config --libs)" GDAL_CFLAGS="$(gdal-config --cflags)"``.

**Windows one-click installer**

  A self-contained NSIS installer (``anuga-viewer-windows-setup.exe``)
  is now provided on the Releases page.  It registers ``.sww`` file
  associations, adds Start Menu and Desktop shortcuts, and includes a
  standard uninstaller.

**Per-tile download progress**

  A progress counter (e.g. ``[OSM] tile  5/20``) is printed to the
  terminal while map tiles are fetched, giving feedback during the
  initial download on slower connections.

Bug Fixes
~~~~~~~~~

- **ESRI satellite tiles saved with wrong extension** — ESRI serves
  JPEG tiles despite no format hint in the URL; tiles are now detected
  by magic bytes (``0xFF 0xD8``) and saved as ``.jpg``.

- **Stale GDAL libs in AppImage** — ``linuxdeploy`` only adds libraries,
  never removes them; old GDAL deps persisted across builds until
  ``AppDir/usr/lib`` is cleared at the start of each ``make appimage`` run.


v0.5.4 — 2026-05-31
---------------------

New Features
~~~~~~~~~~~~

**Precomputed max quantities** (faster startup for large simulations)

  When an SWW file was produced with ANUGA's ``Collect_max_quantities_operator``
  (or ``set_collect_max_quantities``), the viewer reads the pre-stored centroid
  arrays (``max_stage_c``, ``max_depth_c``, ``max_speed_c``, ``max_uh_c``)
  directly instead of scanning every timestep.  This can reduce startup time
  significantly for large multi-processor simulations.  For SWW files without
  these variables the viewer falls back to scanning all timesteps as before.

**Independent bedslope texture cycling** (``t`` key)

  The ``t`` key now controls only the bedslope texture, independently of the
  water colour mode and transparency.  The available modes cycle in sequence
  (only modes with tiles present are offered):

  ============= =====================================================
  Mode          Bedslope appearance
  ============= =====================================================
  ``colour``    Terrain shaded by elevation (no texture)
  ``osm``       OpenStreetMap tiles draped over terrain
  ``satellite`` ESRI satellite imagery draped over terrain
  ============= =====================================================

  A ``-texture`` file on the command line adds a ``map`` mode alongside
  ``colour``.  Water transparency is now fully independent of ``t``.

**Independent colour range endpoint controls**

  The colour scale endpoints can now be adjusted independently:

  ======= ============================================================
  Key     Effect
  ======= ============================================================
  ``]``   Increase the right endpoint (max) by one step
  ``[``   Decrease the right endpoint (max) by one step
  ``}``   Increase the left endpoint (min) by one step (stage modes)
  ``{``   Decrease the left endpoint (min) by one step (stage modes)
  ``.``   Pan the entire range right by one step (stage modes)
  ``,``   Pan the entire range left by one step (stage modes)
  ======= ============================================================

  The step size is proportional to the current range width so nudges
  stay responsive at any zoom level.  Neither endpoint will cross zero
  in the direction it came from.

  Previously ``[`` / ``]`` zoomed symmetrically around the range
  midpoint, making it hard to set one bound without disturbing the other.

**Smarter colour range defaults**

  Colour scale limits are now initialised from actual data values:

  - Stage and max-stage ranges are detected from the wet-cell values at
    startup, not the full terrain elevation span.
  - Depth, speed, and momentum limits are set from the per-vertex maxima.
  - All limits are rounded to a *nice* ``{1, 2, 5} × 10ⁿ`` boundary.

Bug Fixes
~~~~~~~~~

- **Map texture distorted at startup** — OSG's default power-of-two
  requirement was silently downscaling GeoTIFFs with non-power-of-two
  dimensions (e.g. 2048 × 1392 → 2048 × 1024, a 26 % height loss).
  Fixed with ``setResizeNonPowerOfTwoHint(false)``; modern OpenGL handles
  non-power-of-two textures natively.

- **Map tile reloaded unnecessarily at startup** — the bedslope constructor
  called ``sww->getBedslopeTexture()`` even when the viewer starts in
  untextured mode, triggering a redundant disk read on every launch.

- **CM_MAX_STAGE colour scale wrong** — was mapping max-depth values through
  the depth colour scale instead of mapping absolute max-stage elevation
  through the stage scale.  Now uses the same ``stageoffset`` /
  ``stageheightmax`` reference as ``CM_STAGE``.

- **Colour range keys did not repaint water surface** — nudging the colour
  scale required waiting for the next timestep change before the new range
  was visible.  A forced refresh is now triggered immediately.


v0.5.2 — 2026-05-24
---------------------

New Features
~~~~~~~~~~~~

**Three-state view mode cycling** (``t`` key)

  With an OSM or satellite texture loaded, pressing ``t`` now cycles through
  three distinct view modes:

  =================== ================================================
  Mode                Description
  =================== ================================================
  ``landscape (osm)`` Map tiles on terrain, water surface hidden —
                      pure map view for navigating the domain
  ``colour (osm)``    Water coloured by quantity, map tile background
  ``colour``          Water coloured by quantity, plain terrain
  =================== ================================================

  The viewer opens in ``landscape (osm)`` mode so the terrain map is
  immediately visible.  Pressing ``t`` once reveals the flood with the
  map as a background; pressing again hides the map.

**Stage colour scale relative to domain elevation** (``-stagemin``)

  The stage colour mode now shows stage elevation above the domain's
  lowest bedslope point (auto-detected from the SWW file) rather than
  above absolute zero.  This makes the default ``heightmax`` of 1.0 m
  give a meaningful colour range for typical shallow-water simulations
  even when the domain sits at 600+ m above sea level.

  Use ``-stagemin <float>`` to set a custom reference elevation (e.g.
  ``-stagemin 620`` for a domain whose lowest point is 620 m ASL).
  Combine with ``-hmax`` to set the upper bound:
  ``-stagemin 620 -hmax 10`` colours the range 620–630 m.


Bug Fixes
~~~~~~~~~

- **Bedslope texture suppressed after file refresh** — ``onRefreshData()``
  was unconditionally setting the geometry colour array to the default brown,
  which in ``GL_MODULATE`` mode multiplied against the active map tile
  texture and made it nearly invisible.  The colour is now white when a
  texture is active, and ``onRefreshTextured()`` is called at the end of
  every refresh to restore the correct tex-coord array and material diffuse.


v0.5.3 — 2026-05-25
---------------------

New Features
~~~~~~~~~~~~

**Natural water colour mode** (``CM_BLUE``)

  A new ``CM_BLUE`` mode renders the water surface as a flat steel blue with
  a sphere-mapped environment reflection, giving a realistic water appearance
  without heat-map colouring.  This is now the first (default) colour mode.
  Press ``v`` to advance to the existing stage / depth / speed / momentum /
  max-* modes.

Bug Fixes
~~~~~~~~~

- **AppImage resources not found** — ``fonts/`` and ``images/`` were not
  bundled inside the AppImage.  They are now included under ``usr/bin/`` and
  located via ``SWOLLEN_BINDIR=$APPDIR/usr/bin`` in a custom ``AppRun``
  script, so the AppImage works from any working directory.

- **Makefile default target rebuilt only one object** — placing
  ``-include $(OBJ:.o=.d)`` before the ``$(TARGET)`` rule allowed ``.d``
  dependency files to hijack the default target.  Moved to after the target
  rule; ``make`` now rebuilds the full binary as expected.


v0.5.1 — 2026-05-23
---------------------

Bug Fixes
~~~~~~~~~

- **Momentum units garbled** — ``m²/s`` (UTF-8 superscript) has been replaced
  with ``m^2/s`` (plain ASCII) everywhere it appears: the ``-help`` text, the
  HUD colour-scale label, and the timeseries plot y-axis.

- **Help screen unreadable** — ``-help`` previously printed hundreds of lines
  of OSG internal options, burying the viewer's own flags.  It now shows a
  compact, single-screen summary of viewer options and keyboard shortcuts.
  The full OSG reference is still accessible via ``--osg-help``.


v0.5.0 — 2026-05-23
---------------------

New Features
~~~~~~~~~~~~

**Automatic OpenStreetMap texture draping**

  When an SWW file contains georeferencing metadata (UTM zone and hemisphere),
  the viewer automatically downloads OpenStreetMap tiles and drapes them as a
  texture over the bedslope terrain — no extra flags required.  The resulting
  GeoTIFF is cached next to the SWW file so subsequent launches use it
  instantly.

  Attribution: map data © OpenStreetMap contributors —
  `openstreetmap.org/copyright <https://www.openstreetmap.org/copyright>`_

**Satellite imagery option** (``-maptiles satellite``)

  Pass ``-maptiles satellite`` to use ESRI World Imagery instead of the
  default OpenStreetMap street map.  Both GeoTIFFs are cached independently,
  so you can switch between them without re-downloading.

  Attribution: imagery © Esri, Maxar, Earthstar Geographics, and GIS User
  Community

**Map tile source flag** (``-maptiles osm|satellite|none``)

  ============= =====================================================
  Value         Effect
  ============= =====================================================
  ``osm``       OpenStreetMap street map (default)
  ``satellite`` ESRI World Imagery
  ``none``      Skip tile fetch; show bedslope without texture
  ============= =====================================================

Bug Fixes
~~~~~~~~~

- **UTM zone not read from SWW** — the zone, hemisphere, and corner-offset
  attributes were read *after* ``nc_close()``, so all NetCDF calls silently
  failed and the zone was reported as −1.  Moved all global-attribute reads
  to before the file is closed.

- **GDAL path compiled out** — the Makefile linked ``-lgdal`` but never
  defined ``-DHAVE_GDAL``, so ``osmtexture.cpp`` always compiled the no-op
  stub.  ``GDAL_CFLAGS`` and ``-DHAVE_GDAL`` are now set automatically when
  ``gdal-config`` is present.


v0.4.0 — 2026-05-21
---------------------

New Features
~~~~~~~~~~~~

**Timeseries plot for dry points**

  Shift + left-click now works anywhere on the terrain, not just on wet
  triangles.  Clicking a dry area shows the timeseries of the selected
  quantity at that point for the full simulation duration.

**Timeseries quantity matches colour mode**

  The timeseries graph always shows the same quantity as the active colour
  mode.  Pressing ``v`` or ``V`` to change colour mode now immediately
  updates the graph — no need to re-click the point.

**Improved timeseries graph appearance**

  The graph panel now uses a semi-transparent navy background that lets the
  3D scene show through.  The data line is 2.5 px wide and the grid border
  is 1.5 px wide, making both clearly visible.  Y-axis labels include the
  quantity unit (m, m/s, m²/s).

Bug Fixes
~~~~~~~~~

- **Timeseries graph invisible** — the background panel was assigned to
  OSG's ``TRANSPARENT_BIN``, which caused it to be rendered *after* all
  opaque geometry and paint over the grid and data line.  Removed the hint
  so the geode draws in insertion order (background first, then lines on
  top).

- **AppImage crash on startup** — ``libfreetype.so.6`` was not bundled in
  the AppImage (linuxdeploy blacklists it as "standard"), but conda
  environments can expose an incompatible version.  The library is now
  included explicitly.


v0.3.0 — 2026-05-21
---------------------

`GitHub release (v0.3.0) <https://github.com/anuga-community/anuga-viewer/releases/tag/v0.3.0>`_

New Features
~~~~~~~~~~~~

**Stage colour mode** — current absolute water surface elevation is now the
first (default) colour mode.  The full cycle (``v`` / ``V``) is: stage →
depth → speed → momentum → max depth → max speed → max momentum → max stage.

**Reverse colour mode cycling** (``V``)

  Press ``V`` (Shift+v) to step backwards through the colour modes.

**Keyboard pan for touchpad users** (Shift + arrow keys)

  Hold Shift and press any arrow key to pan the camera.  Each keypress moves
  the scene by 3 % of the current eye distance, so panning stays proportional
  at any zoom level.  This provides middle-mouse-button panning for users on
  touchpads.

Bug Fixes
~~~~~~~~~

- **Camera reset** (``x`` key) — now reliably resets the view to the default
  position.  Previously the reset was queued as an event and did not always
  fire.


v0.2.0 — 2026-05-20
---------------------

`GitHub release (v0.2.0) <https://github.com/anuga-community/anuga-viewer/releases/tag/v0.2.0>`_

New Features
~~~~~~~~~~~~

**Seven water colour modes** (cycle with ``v``)

  Four new *max-over-time* modes join the existing momentum, speed, and depth
  modes.  The max modes are computed once when the file is opened and show the
  worst-case flood extent frozen in time, independent of the current animation
  timestep:

  - **max depth** — peak water depth at each point over all timesteps
  - **max speed** — peak flow speed at each point over all timesteps
  - **max momentum** — peak momentum magnitude at each point over all timesteps (m²/s)
  - **max stage** — depth above bed at the moment of peak stage (high-water mark)

**Interactive vertical exaggeration** (``z`` / ``Z`` keys)

  Press ``Z`` to exaggerate or ``z`` to flatten the vertical scale.  Each
  keypress changes the scale by a factor of 1.5.  The current multiplier is
  shown in the HUD alongside the other status lines.  The ``-scale`` command-line
  option sets the initial value.

**Interactive colour scale** (``[`` / ``]`` keys)

  Nudge the colour saturation scale for the active mode up or down by 20%
  without leaving the viewer.  The mode name and current scale value are shown
  in the HUD.  New ``-speedmax`` and ``-momentummax`` command-line options set
  the initial values.

Bug Fixes
~~~~~~~~~

- **Lighting at non-unit z scale** — surface normals are now recomputed in
  world space when vertical exaggeration is changed, giving correct shading at
  any scale.  Previously, normals were distorted by the inverse-transpose of the
  scale transform, making gently-sloping surfaces appear to be lit from the side.

- **Speed colour mode** — speed is now computed as ``momentum_magnitude / depth`` using
  raw NetCDF values in metres, not normalised vertex coordinates.  Previously,
  physically reasonable speeds required an unrealistically large ``speedmax``
  (≈ 1000 m/s).

- **Colour gradient direction** — the gradient was inverted (red = low,
  blue = high).  It now follows the standard heatmap convention: blue = low,
  green = mid, red = high.

- **Depth colour mode** — was rendering as uniform grey.  Now uses the same
  blue→green→red gradient scaled to ``heightmax`` metres.

- **Switching colour modes** — pressing ``v`` now immediately redraws the water
  surface.  Previously the display was not updated until the next timestep
  change.

- **Max colour modes animation** — the water surface geometry is now frozen at
  the high-water mark when in any max mode.  Previously the mesh still animated
  with the current timestep, causing flickering wet/dry changes.

- **Startup window** — the viewer now opens in a decorated window (1024 × 768)
  rather than a borderless full-screen-sized window.


v0.1.0 — 2026-05-19
---------------------

`GitHub release (v0.1.0) <https://github.com/anuga-community/anuga-viewer/releases/tag/v0.1.0>`_

First packaged release.  Pre-built packages available for Linux (AppImage),
macOS (DMG), and Windows (ZIP).

Includes the core ANUGA Viewer features:

- Animated 3D water surface over bedslope terrain
- Bedslope texture mapping (projected or GDAL georeferenced)
- Water colour modes: momentum, speed, depth
- Timeseries plot on shift+click
- Wireframe, culling, lighting, and grid overlay toggles
- Camera path recording and JPEG frame export for movie production
- Skybox environment
