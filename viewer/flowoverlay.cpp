/*
    FlowOverlay class

    Velocity arrows and streamlines drawn on the water surface.

    An OpenSceneGraph viewer for ANUGA .sww files.
*/

#include <flowoverlay.h>
#include <osg/Depth>
#include <osg/LineWidth>
#include <osg/StateSet>
#include <cmath>
#include <cstdio>
#include <algorithm>

#define FLOW_SPACING_DEFAULT 36.0f  // screen pixels between arrows (streamlines: half)
#define FLOW_SPACING_MIN 10.0f
#define FLOW_SPACING_MAX 300.0f
#define FLOW_MIN_DEPTH 0.001f      // m: shallower cells are treated as dry (sheet flow on a road is mm deep)
#define FLOW_LIFT_M 0.05f          // m: lines sit this far above the water so it does not hide them
#define FLOW_MAX_CELLS 4000000     // grid cap: past this the cells grow, whatever the zoom


FlowOverlay::FlowOverlay(SWWReader* sww)
	: _sww(sww), _mode(FLOW_OFF), _spacingPx(FLOW_SPACING_DEFAULT), _minDepth(FLOW_MIN_DEPTH),
	  _dirty(true), _hasMomentum(true), _lastTimestep((unsigned int)-1),
	  _lastRefSpeed(-1.0f), _lastDataMode(-1), _drawn(0), _samplesValid(false)
{
	_node = new osg::Geode;
	_node->setName("flowoverlay");

	_verts = new osg::Vec3Array;
	_cols  = new osg::Vec4Array;

	// Two drawables over the same lines: a dark halo underneath, then the
	// speed colours on top, so the lines read over any water or ground colour.
	osg::ref_ptr<osg::Geometry> halo = new osg::Geometry;
	halo->setUseDisplayList(false);
	halo->setUseVertexBufferObjects(true);
	halo->setVertexArray(_verts.get());
	osg::ref_ptr<osg::Vec4Array> black = new osg::Vec4Array;
	black->push_back(osg::Vec4(0.0f, 0.0f, 0.0f, 1.0f));
	halo->setColorArray(black.get(), osg::Array::BIND_OVERALL);
	halo->addPrimitiveSet(new osg::DrawArrays(osg::PrimitiveSet::LINES, 0, 0));
	osg::StateSet* hs = halo->getOrCreateStateSet();
	hs->setAttributeAndModes(new osg::LineWidth(4.0f), osg::StateAttribute::ON);
	hs->setRenderBinDetails(20, "RenderBin");

	_geom = new osg::Geometry;
	_geom->setUseDisplayList(false);
	_geom->setUseVertexBufferObjects(true);
	_geom->setVertexArray(_verts.get());
	_geom->setColorArray(_cols.get(), osg::Array::BIND_PER_VERTEX);
	_geom->addPrimitiveSet(new osg::DrawArrays(osg::PrimitiveSet::LINES, 0, 0));
	osg::StateSet* gs = _geom->getOrCreateStateSet();
	gs->setAttributeAndModes(new osg::LineWidth(2.0f), osg::StateAttribute::ON);
	gs->setRenderBinDetails(21, "RenderBin");
	osg::Depth* depth = new osg::Depth;
	depth->setFunction(osg::Depth::LEQUAL);   // drawn exactly over its own halo
	gs->setAttributeAndModes(depth, osg::StateAttribute::ON);

	_node->addDrawable(halo.get());
	_node->addDrawable(_geom.get());

	osg::StateSet* ss = _node->getOrCreateStateSet();
	ss->setMode(GL_LIGHTING, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	ss->setMode(GL_BLEND, osg::StateAttribute::OFF);
	ss->setTextureMode(0, GL_TEXTURE_2D, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	ss->setTextureMode(1, GL_TEXTURE_2D, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	ss->setTextureMode(1, GL_TEXTURE_GEN_S, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);
	ss->setTextureMode(1, GL_TEXTURE_GEN_T, osg::StateAttribute::OFF | osg::StateAttribute::OVERRIDE);

	_node->setNodeMask(0);   // off until a style is chosen

	_xmin = _xmax = _ymin = _ymax = 0.0f;
	_focusX = _focusY = _upp = _half = 0.0f;
	_builtFocusX = _builtFocusY = _builtUpp = _builtHalf = 0.0f;
}


void FlowOverlay::setMode(Mode m)
{
	if (m == _mode) return;
	_mode = m;
	_dirty = true;
	_node->setNodeMask(m == FLOW_OFF ? 0 : ~0u);
}


void FlowOverlay::setSpacing(float px)
{
	if (px < FLOW_SPACING_MIN) px = FLOW_SPACING_MIN;
	if (px > FLOW_SPACING_MAX) px = FLOW_SPACING_MAX;
	if (px != _spacingPx) { _spacingPx = px; _dirty = true; }
}


void FlowOverlay::nudgeSpacing(int dir)
{
	// n steps through a fixed set, sparser each time, then wraps round to the
	// densest and on back to the default; N goes the other way
	static const float L[] = { 16.0f, 24.0f, FLOW_SPACING_DEFAULT, 48.0f, 64.0f, 96.0f };
	const int nl = (int)(sizeof(L) / sizeof(L[0]));
	if (dir == 0) return;
	int at = -1;
	for (int k = 0; k < nl; k++) if (fabs(_spacingPx - L[k]) < 0.01f) at = k;
	int next;
	if (dir < 0)   // sparser
	{
		if (at >= 0) next = (at + 1) % nl;
		else { next = 0; while (next < nl && L[next] <= _spacingPx) next++; if (next == nl) next = 0; }
	}
	else           // denser
	{
		if (at >= 0) next = (at + nl - 1) % nl;
		else { next = nl - 1; while (next >= 0 && L[next] >= _spacingPx) next--; if (next < 0) next = nl - 1; }
	}
	setSpacing(L[next]);
}


void FlowOverlay::setView(float focusX, float focusY, float unitsPerPixel, float halfExtent)
{
	_focusX = focusX; _focusY = focusY; _upp = unitsPerPixel; _half = halfExtent;
	if (_mode == FLOW_OFF || !(unitsPerPixel > 0.0f)) return;
	if (!(_builtUpp > 0.0f)) { _dirty = true; return; }
	float zoom = unitsPerPixel / _builtUpp;
	float moved = sqrt((focusX - _builtFocusX) * (focusX - _builtFocusX) +
	                   (focusY - _builtFocusY) * (focusY - _builtFocusY));
	if (zoom > 1.15f || zoom < 1.0f / 1.15f || moved > 0.25f * _builtHalf ||
	    halfExtent > 1.3f * _builtHalf)
		_dirty = true;
}


std::string FlowOverlay::statusText() const
{
	if (_mode == FLOW_OFF) return "off";
	if (!_hasMomentum) return "no velocity in this file";
	char buf[112];
	snprintf(buf, sizeof(buf), "%s, %.0f px apart (n)  %zu drawn",
	         _mode == FLOW_ARROWS ? "arrows" : "streamlines",
	         _mode == FLOW_ARROWS ? _spacingPx : 0.5f * _spacingPx, _drawn);
	return std::string(buf);
}


osg::Vec4 FlowOverlay::colourFor(float speed) const
{
	// the ANUGA GUI's streamline colours: white where the water is slow, through
	// cyan and green to yellow where it is fast, relative to the reference speed
	static const float C[8][3] = {
		{1.00f, 1.00f, 1.00f}, {0.80f, 0.92f, 1.00f}, {0.55f, 0.84f, 1.00f}, {0.27f, 0.78f, 1.00f},
		{0.24f, 0.88f, 0.78f}, {0.35f, 0.92f, 0.47f}, {0.75f, 0.94f, 0.27f}, {1.00f, 0.88f, 0.24f} };
	float ref = _sww->getFlowReferenceSpeed();
	float t = ref > 0.0f ? speed / ref : 0.0f;
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;
	float f = t * 7.0f;
	int i = (int)f;
	if (i > 6) i = 6;
	float w = f - i;
	return osg::Vec4(C[i][0] + w * (C[i+1][0] - C[i][0]),
	                 C[i][1] + w * (C[i+1][1] - C[i][1]),
	                 C[i][2] + w * (C[i+1][2] - C[i][2]), 1.0f);
}


void FlowOverlay::update(unsigned int timestep)
{
	if (_mode == FLOW_OFF) return;

	float ref = _sww->getFlowReferenceSpeed();
	int dm = (int)_sww->getDataMode();
	if (timestep != _lastTimestep || dm != _lastDataMode)
	{
		_samplesValid = false;
		_dirty = true;
	}
	if (ref != _lastRefSpeed) _dirty = true;
	if (!_dirty) return;

	_lastTimestep = timestep;
	_lastRefSpeed = ref;
	_lastDataMode = dm;
	_dirty = false;
	rebuild();
}


float FlowOverlay::unitsPerPixel() const
{
	if (_upp > 0.0f) return _upp;
	// no view reported yet: the whole mesh over about 1000 pixels
	float longer = (std::max)(_xmax - _xmin, _ymax - _ymin);
	return longer > 0.0f ? longer / 1000.0f : 1.0f;
}


void FlowOverlay::rebuild()
{
	_verts->clear();
	_cols->clear();
	_drawn = 0;

	if (_xmax <= _xmin) _sww->getModelXYBounds(_xmin, _xmax, _ymin, _ymax);

	if (!_samplesValid)
	{
		_hasMomentum = _sww->getFlowSamples(_samples, _minDepth);
		_samplesValid = true;
	}

	_builtFocusX = _focusX; _builtFocusY = _focusY; _builtUpp = _upp; _builtHalf = _half;

	if (_hasMomentum && !_samples.empty())
	{
		if (_mode == FLOW_ARROWS) addArrows();
		else if (_mode == FLOW_STREAMLINES) addStreamlines();
	}

	_verts->dirty();
	_cols->dirty();
	for (unsigned int d = 0; d < _node->getNumDrawables(); d++)
	{
		osg::Geometry* g = _node->getDrawable(d)->asGeometry();
		if (!g) continue;
		osg::DrawArrays* da = dynamic_cast<osg::DrawArrays*>(g->getPrimitiveSet(0));
		if (da) { da->setCount(_verts->size()); da->dirty(); }
		g->dirtyBound();
	}
}


void FlowOverlay::region(float cell, float& x0, float& y0, float& x1, float& y1) const
{
	// the area in view, clipped to the mesh, its edges on multiples of the
	// cell from the mesh corner so cells do not shift as the view pans
	x0 = _xmin; y0 = _ymin; x1 = _xmax; y1 = _ymax;
	if (_upp > 0.0f && _half > 0.0f)
	{
		x0 = (std::max)(x0, _focusX - _half); x1 = (std::min)(x1, _focusX + _half);
		y0 = (std::max)(y0, _focusY - _half); y1 = (std::min)(y1, _focusY + _half);
		if (x1 <= x0 || y1 <= y0) { x0 = x1 = y0 = y1 = 0.0f; return; }   // looking away from the mesh
	}
	x0 = _xmin + floor((x0 - _xmin) / cell) * cell;
	y0 = _ymin + floor((y0 - _ymin) / cell) * cell;
	x1 = _xmin + ceil((x1 - _xmin) / cell) * cell;
	y1 = _ymin + ceil((y1 - _ymin) / cell) * cell;
}


static bool inTriangle(const SWWReader::FlowSample& s, float px, float py)
{
	float d0 = (s.tx[1] - s.tx[0]) * (py - s.ty[0]) - (s.ty[1] - s.ty[0]) * (px - s.tx[0]);
	float d1 = (s.tx[2] - s.tx[1]) * (py - s.ty[1]) - (s.ty[2] - s.ty[1]) * (px - s.tx[1]);
	float d2 = (s.tx[0] - s.tx[2]) * (py - s.ty[2]) - (s.ty[0] - s.ty[2]) * (px - s.tx[2]);
	bool neg = d0 < 0 || d1 < 0 || d2 < 0, pos = d0 > 0 || d1 > 0 || d2 > 0;
	return !(neg && pos);
}


void FlowOverlay::buildGrid(float cell, Grid& g) const
{
	float x0, y0, x1, y1;
	region(cell, x0, y0, x1, y1);
	// far zoomed in on a large view: grow the cells rather than the memory
	while ((double)((x1 - x0) / cell) * ((y1 - y0) / cell) > FLOW_MAX_CELLS)
	{
		cell *= 1.5f;
		region(cell, x0, y0, x1, y1);
	}
	g.size = cell;
	g.x0 = x0; g.y0 = y0;
	g.nx = (int)ceil((x1 - x0) / cell);
	g.ny = (int)ceil((y1 - y0) / cell);
	if (g.nx < 1 || g.ny < 1 || x1 <= x0) { g.nx = g.ny = 0; g.cells.clear(); return; }

	size_t nc = (size_t)g.nx * g.ny;
	std::vector<float> su(nc, 0.0f), sv(nc, 0.0f), sz(nc, -1e30f);
	std::vector<int> n(nc, 0);
	for (size_t k = 0; k < _samples.size(); k++)
	{
		const SWWReader::FlowSample& s = _samples[k];
		// a triangle larger than a cell covers every cell whose centre lies
		// inside it, not only the one holding its own centre, so a fine grid
		// over a coarse part of the mesh has no holes in it (and nothing
		// spills past the mesh's edge into a hole)
		float bx0 = (std::min)((std::min)(s.tx[0], s.tx[1]), s.tx[2]), bx1 = (std::max)((std::max)(s.tx[0], s.tx[1]), s.tx[2]);
		float by0 = (std::min)((std::min)(s.ty[0], s.ty[1]), s.ty[2]), by1 = (std::max)((std::max)(s.ty[0], s.ty[1]), s.ty[2]);
		int i0 = (int)floor((bx0 - x0) / cell), i1 = (int)floor((bx1 - x0) / cell);
		int j0 = (int)floor((by0 - y0) / cell), j1 = (int)floor((by1 - y0) / cell);
		int ic = (int)floor((s.x - x0) / cell), jc = (int)floor((s.y - y0) / cell);
		if (i1 < 0 || j1 < 0 || i0 >= g.nx || j0 >= g.ny) continue;   // outside the view
		for (int j = (std::max)(j0, 0); j <= (std::min)(j1, g.ny - 1); j++)
			for (int i = (std::max)(i0, 0); i <= (std::min)(i1, g.nx - 1); i++)
			{
				if (!(i == ic && j == jc) && !inTriangle(s, x0 + (i + 0.5f) * cell, y0 + (j + 0.5f) * cell)) continue;
				size_t c = (size_t)j * g.nx + i;
				su[c] += s.u; sv[c] += s.v; n[c]++;
				if (s.z > sz[c]) sz[c] = s.z;   // highest water in the cell: lines stay on top of it
			}
	}
	g.cells.assign(nc, Cell());
	for (size_t c = 0; c < nc; c++)
	{
		Cell& cl = g.cells[c];
		cl.wet = n[c] > 0;
		cl.u = cl.wet ? su[c] / n[c] : 0.0f;
		cl.v = cl.wet ? sv[c] / n[c] : 0.0f;
		cl.z = cl.wet ? sz[c] : 0.0f;
	}
}


bool FlowOverlay::sample(const Grid& g, float x, float y, float& u, float& v, float& z) const
{
	// the cell the point is in must be wet: wet/dry edges stay where the data puts them
	int ci = (int)floor((x - g.x0) / g.size), cj = (int)floor((y - g.y0) / g.size);
	if (ci < 0 || cj < 0 || ci >= g.nx || cj >= g.ny || !g.cells[(size_t)cj * g.nx + ci].wet) return false;

	// bilinear between the four nearest cell centres, over the wet ones only
	float fx = (x - g.x0) / g.size - 0.5f, fy = (y - g.y0) / g.size - 0.5f;
	int i0 = (int)floor(fx), j0 = (int)floor(fy);
	float tx = fx - i0, ty = fy - j0;
	float wsum = 0.0f;
	u = v = z = 0.0f;
	for (int dj = 0; dj <= 1; dj++)
		for (int di = 0; di <= 1; di++)
		{
			int i = i0 + di, j = j0 + dj;
			if (i < 0 || j < 0 || i >= g.nx || j >= g.ny) continue;
			const Cell& c = g.cells[(size_t)j * g.nx + i];
			if (!c.wet) continue;
			float wgt = (di ? tx : 1.0f - tx) * (dj ? ty : 1.0f - ty);
			u += wgt * c.u; v += wgt * c.v; z += wgt * c.z; wsum += wgt;
		}
	if (wsum <= 1e-6f) return false;
	u /= wsum; v /= wsum; z /= wsum;
	return true;
}


float FlowOverlay::meshSpacing() const
{
	// the median triangle size among the wet triangles in view
	float x0 = _xmin, y0 = _ymin, x1 = _xmax, y1 = _ymax;
	if (_upp > 0.0f && _half > 0.0f)
	{
		x0 = _focusX - _half; x1 = _focusX + _half;
		y0 = _focusY - _half; y1 = _focusY + _half;
	}
	std::vector<float> s;
	for (size_t k = 0; k < _samples.size(); k++)
	{
		const SWWReader::FlowSample& f = _samples[k];
		if (f.x >= x0 && f.x <= x1 && f.y >= y0 && f.y <= y1) s.push_back(f.size);
	}
	if (s.empty()) return 0.0f;
	std::nth_element(s.begin(), s.begin() + s.size() / 2, s.end());
	return s[s.size() / 2];
}


void FlowOverlay::addHead(const osg::Vec3& tip, const osg::Vec3& dir, float len, const osg::Vec4& col)
{
	osg::Vec3 perp(-dir.y(), dir.x(), 0.0f);
	osg::Vec3 back = tip - dir * len;
	_verts->push_back(tip); _verts->push_back(back + perp * (0.5f * len));
	_verts->push_back(tip); _verts->push_back(back - perp * (0.5f * len));
	for (int k = 0; k < 4; k++) _cols->push_back(col);
}


void FlowOverlay::addArrows()
{
	float want = _spacingPx * unitsPerPixel();
	float mesh = 0.7f * meshSpacing();
	if (want < mesh)
	{
		// zoomed in past the mesh: arrows on the screen spacing, read from a
		// field on the mesh's own scale (bilinear), so they do not thin out to
		// one per triangle
		Grid g;
		buildGrid(mesh, g);
		if (g.cells.empty()) return;
		float x0, y0, x1, y1;
		region(want, x0, y0, x1, y1);
		float ref = _sww->getFlowReferenceSpeed();
		float lift = FLOW_LIFT_M * _sww->getModelScale();
		int nx = (int)ceil((x1 - x0) / want), ny = (int)ceil((y1 - y0) / want);
		for (int j = 0; j < ny; j++)
			for (int i = 0; i < nx; i++)
			{
				float x = x0 + (i + 0.5f) * want, y = y0 + (j + 0.5f) * want, u, v, z;
				if (!sample(g, x, y, u, v, z)) continue;
				float speed = sqrt(u * u + v * v);
				if (speed < 0.01f * ref) continue;
				float len = 0.9f * want * speed / ref;
				if (len > 1.4f * want) len = 1.4f * want;
				if (len < 0.3f * want) len = 0.3f * want;
				osg::Vec3 dir(u / speed, v / speed, 0.0f);
				osg::Vec3 mid(x, y, z + lift);
				osg::Vec3 tail = mid - dir * (0.5f * len), tip = mid + dir * (0.5f * len);
				osg::Vec4 col = colourFor(speed);
				_verts->push_back(tail); _verts->push_back(tip);
				_cols->push_back(col); _cols->push_back(col);
				addHead(tip, dir, 0.35f * len, col);
				_drawn++;
			}
		return;
	}

	Grid g;
	buildGrid(want, g);
	if (g.cells.empty()) return;
	float size = g.size;

	// arrow position = average of the triangle centres in the cell, so no arrow
	// sits on the dry part of a cell the water only just reaches
	size_t nc = (size_t)g.nx * g.ny;
	std::vector<float> sx(nc, 0.0f), sy(nc, 0.0f);
	std::vector<int> n(nc, 0);
	for (size_t k = 0; k < _samples.size(); k++)
	{
		const SWWReader::FlowSample& s = _samples[k];
		int i = (int)floor((s.x - g.x0) / size), j = (int)floor((s.y - g.y0) / size);
		if (i < 0 || j < 0 || i >= g.nx || j >= g.ny) continue;
		size_t c = (size_t)j * g.nx + i;
		sx[c] += s.x; sy[c] += s.y; n[c]++;
	}

	float ref = _sww->getFlowReferenceSpeed();
	float lift = FLOW_LIFT_M * _sww->getModelScale();
	for (size_t c = 0; c < nc; c++)
	{
		const Cell& cl = g.cells[c];
		if (!cl.wet) continue;
		float speed = sqrt(cl.u * cl.u + cl.v * cl.v);
		if (speed < 0.01f * ref) continue;           // still water: no arrow
		float len = 0.9f * size * speed / ref;
		if (len > 1.4f * size) len = 1.4f * size;
		if (len < 0.3f * size) len = 0.3f * size;   // slow water still shows its direction

		osg::Vec3 dir(cl.u / speed, cl.v / speed, 0.0f);
		// a cell inside a larger triangle, holding no triangle centre: its own centre
		size_t ci = c % g.nx, cj = c / g.nx;
		osg::Vec3 mid(n[c] ? sx[c] / n[c] : g.x0 + (ci + 0.5f) * size,
		              n[c] ? sy[c] / n[c] : g.y0 + (cj + 0.5f) * size, cl.z + lift);
		osg::Vec3 tail = mid - dir * (0.5f * len), tip = mid + dir * (0.5f * len);
		osg::Vec4 col = colourFor(speed);
		_verts->push_back(tail); _verts->push_back(tip);
		_cols->push_back(col); _cols->push_back(col);
		addHead(tip, dir, 0.35f * len, col);
		_drawn++;
	}
}


void FlowOverlay::addStreamlines()
{
	// lines half the arrow spacing apart, traced through a field on a grid
	// twice as fine again, so they follow the flow's detail
	// Zoomed in past the mesh, a field that fine would be mostly empty cells
	// and every line would stop at the first one: the field cell is kept no
	// finer than the triangles in view, while the line spacing stays on screen.
	float dsep = 0.5f * _spacingPx * unitsPerPixel();   // line spacing
	Grid g;
	buildGrid((std::max)(0.5f * dsep, 0.7f * meshSpacing()), g);
	if (g.cells.empty()) return;
	float size = g.size;
	float gx1 = g.x0 + g.nx * size, gy1 = g.y0 + g.ny * size;

	float occ = 0.5f * dsep;                  // occupancy cell
	int ox = (int)ceil((gx1 - g.x0) / occ) + 1, oy = (int)ceil((gy1 - g.y0) / occ) + 1;
	std::vector<int> owner((size_t)ox * oy, -1);
	float ref = _sww->getFlowReferenceSpeed();
	float still = 0.01f * ref;               // slower than this ends a line
	float h = (std::min)(0.3f * size, 0.15f * dsep);   // step
	int maxSteps = (int)(4.0f * (std::max)(gx1 - g.x0, gy1 - g.y0) / h);
	if (maxSteps > 200000) maxSteps = 200000;
	float lift = FLOW_LIFT_M * _sww->getModelScale();

	struct P { osg::Vec3 p; float speed; };
	int lineId = 0;

	// Seeds: first the wet points on a dsep grid, fastest first; then, as each
	// line is accepted, points one spacing to either side of it, tried before
	// any grid seed (Jobard & Lefer 1997).  That fills the flow with long,
	// evenly spaced lines rather than short dashes.
	struct Seed { float x, y, speed; };
	std::vector<Seed> gridSeeds;
	for (int sj = 0; sj < (int)ceil((gy1 - g.y0) / dsep); sj++)
		for (int si = 0; si < (int)ceil((gx1 - g.x0) / dsep); si++)
		{
			Seed sd = { g.x0 + (si + 0.5f) * dsep, g.y0 + (sj + 0.5f) * dsep, 0.0f };
			float u, v, z;
			if (!sample(g, sd.x, sd.y, u, v, z)) continue;
			sd.speed = sqrt(u * u + v * v);
			if (sd.speed >= still) gridSeeds.push_back(sd);
		}
	std::sort(gridSeeds.begin(), gridSeeds.end(),
	          [](const Seed& a, const Seed& b) { return a.speed > b.speed; });
	std::vector<Seed> sideSeeds;   // a stack: the newest line's neighbours first
	size_t nextGrid = 0;

	while (true)
	{
		Seed sd;
		if (!sideSeeds.empty()) { sd = sideSeeds.back(); sideSeeds.pop_back(); }
		else if (nextGrid < gridSeeds.size()) sd = gridSeeds[nextGrid++];
		else break;

		float x0 = sd.x, y0 = sd.y;
		int oi = (int)floor((x0 - g.x0) / occ), oj = (int)floor((y0 - g.y0) / occ);
		if (oi < 0 || oj < 0 || oi >= ox || oj >= oy) continue;
		if (owner[(size_t)oj * ox + oi] >= 0) continue;
		float u, v, z;
		if (!sample(g, x0, y0, u, v, z)) continue;
		if (sqrt(u * u + v * v) < still) continue;

		std::vector<P> back, fwd;
		for (int sgn = -1; sgn <= 1; sgn += 2)
		{
			std::vector<P>& out = sgn > 0 ? fwd : back;
			float x = x0, y = y0;
			for (int k = 0; k < maxSteps; k++)
			{
				float u1, v1, z1;
				if (!sample(g, x, y, u1, v1, z1)) break;
				float s1 = sqrt(u1 * u1 + v1 * v1);
				if (s1 < still) break;
				if (k > 0 || sgn > 0) { P q = { osg::Vec3(x, y, z1 + lift), s1 }; out.push_back(q); }
				// midpoint step along the direction field
				float xm = x + sgn * 0.5f * h * u1 / s1, ym = y + sgn * 0.5f * h * v1 / s1;
				float u2, v2, z2;
				if (!sample(g, xm, ym, u2, v2, z2)) break;
				float s2 = sqrt(u2 * u2 + v2 * v2);
				if (s2 < still) break;
				float xn = x + sgn * h * u2 / s2, yn = y + sgn * h * v2 / s2;
				int ni = (int)floor((xn - g.x0) / occ), nj = (int)floor((yn - g.y0) / occ);
				if (ni < 0 || nj < 0 || ni >= ox || nj >= oy) break;
				int o = owner[(size_t)nj * ox + ni];
				if (o >= 0 && o != lineId) break;     // too close to another line
				x = xn; y = yn;
			}
		}

		std::vector<P> line(back.rbegin(), back.rend());
		line.insert(line.end(), fwd.begin(), fwd.end());
		if (line.size() < 2 || (line.size() - 1) * h < 1.5f * dsep) continue;   // too short to read

		for (size_t k = 0; k < line.size(); k++)
		{
			int i = (int)floor((line[k].p.x() - g.x0) / occ), j = (int)floor((line[k].p.y() - g.y0) / occ);
			if (i >= 0 && j >= 0 && i < ox && j < oy) owner[(size_t)j * ox + i] = lineId;
		}
		for (size_t k = 0; k + 1 < line.size(); k++)
		{
			_verts->push_back(line[k].p); _verts->push_back(line[k + 1].p);
			_cols->push_back(colourFor(line[k].speed));
			_cols->push_back(colourFor(line[k + 1].speed));
		}
		// an arrowhead every few spacings, showing which way the water goes
		size_t every = (size_t)ceil(4.0f * dsep / h);
		for (size_t m = every / 2; m + 1 < line.size(); m += every)
		{
			osg::Vec3 d = line[m + 1].p - line[m > 0 ? m - 1 : 0].p;
			d.z() = 0.0f;
			if (d.length() <= 0.0f) continue;
			d.normalize();
			addHead(line[m].p, d, 0.3f * dsep, colourFor(line[m].speed));
		}
		// side seeds one spacing either side of the new line
		size_t stride = (size_t)ceil(dsep / h);
		for (size_t k = 0; k + 1 < line.size(); k += stride)
		{
			osg::Vec3 d = line[k + 1].p - line[k].p;
			d.z() = 0.0f;
			if (d.length() <= 0.0f) continue;
			d.normalize();
			osg::Vec3 perp(-d.y(), d.x(), 0.0f);
			for (int side = -1; side <= 1; side += 2)
			{
				Seed ns = { line[k].p.x() + side * dsep * perp.x(), line[k].p.y() + side * dsep * perp.y(), 0.0f };
				sideSeeds.push_back(ns);
			}
		}
		lineId++;
	}
	_drawn = lineId;
}
