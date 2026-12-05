/*
    FlowOverlay class

    Velocity arrows and streamlines drawn on the water surface.

    An OpenSceneGraph viewer for ANUGA .sww files.
*/

#ifndef FLOWOVERLAY_H
#define FLOWOVERLAY_H

#include <project.h>
#include <swwreader.h>
#include <osg/Geode>
#include <osg/Geometry>
#include <vector>

/**
 * Velocity arrows or streamlines over the water.
 *
 * Spacing is in SCREEN pixels, like the ANUGA GUI's map: zooming in gives
 * more, finer arrows and lines, zooming out fewer, and a long narrow model
 * (a road) gets as many across its width as a square one.  Each frame the
 * viewer reports the point it is looking at and how many model units one
 * pixel covers there (setView); the overlay rebuilds over the part of the
 * mesh in view when that changes enough to matter, so a large mesh stays
 * quick when zoomed in.
 *
 * The flow is first averaged onto a regular grid: arrows are drawn one per
 * wet grid cell, and streamlines are traced through the same gridded field
 * (bilinear between wet cell centres) and kept evenly spaced by an
 * occupancy grid (Jobard & Lefer).  Arrow length is linear in speed, sized
 * by a speed that does not change during the run
 * (SWWReader::getFlowReferenceSpeed), with a minimum length so slow water
 * still shows its direction.  Colours are the ANUGA GUI's: white for slow
 * water through cyan and green to yellow at the reference speed.
 */
class FlowOverlay
{
public:
	enum Mode { FLOW_OFF = 0, FLOW_ARROWS, FLOW_STREAMLINES, FLOW_NUM_OF };

	FlowOverlay(SWWReader* sww);

	osg::Geode* get() { return _node.get(); }

	Mode getMode() const { return _mode; }
	void setMode(Mode m);
	void cycleMode() { setMode((Mode)((_mode + 1) % FLOW_NUM_OF)); }

	/** Screen pixels between arrows (streamlines are half that apart). */
	float getSpacing() const { return _spacingPx; }
	void  setSpacing(float px);
	/** -1 (key n) = the next, sparser spacing, wrapping round to the densest; +1 (N) back. */
	void  nudgeSpacing(int dir);

	/** Water depth (m) below which a cell is treated as dry. */
	void setMinDepth(float d) { _minDepth = d; _dirty = true; }

	/**
	 * The camera, in model coordinates: the point being looked at, model
	 * units per screen pixel there, and the half-size of the area to cover.
	 * Call every frame; it only asks for a rebuild when the zoom changes by
	 * more than 15% or the view moves by a quarter of the area.
	 */
	void setView(float focusX, float focusY, float unitsPerPixel, float halfExtent);

	void forceRefresh() { _dirty = true; }

	/**
	 * Call once a frame, after the water surface has loaded the timestep.
	 * Rebuilds only when something it draws from has changed.
	 */
	void update(unsigned int timestep);

	/** Text for the HUD status line. */
	std::string statusText() const;

private:
	struct Cell { float u, v, z; bool wet; };

	/** The grid the arrows / field are built on: origin, cell size, cells. */
	struct Grid
	{
		float x0, y0, size;
		int nx, ny;
		std::vector<Cell> cells;
	};

	void rebuild();
	void region(float cell, float& x0, float& y0, float& x1, float& y1) const;
	void buildGrid(float cell, Grid& g) const;
	bool sample(const Grid& g, float x, float y, float& u, float& v, float& z) const;
	void addArrows();
	void addStreamlines();
	void addHead(const osg::Vec3& tip, const osg::Vec3& dir, float len, const osg::Vec4& col);
	osg::Vec4 colourFor(float speed) const;
	float unitsPerPixel() const;
	float meshSpacing() const;

	SWWReader* _sww;
	osg::ref_ptr<osg::Geode> _node;
	osg::ref_ptr<osg::Geometry> _geom;
	osg::ref_ptr<osg::Vec3Array> _verts;
	osg::ref_ptr<osg::Vec4Array> _cols;

	Mode _mode;
	float _spacingPx;
	float _minDepth;
	bool _dirty;
	bool _hasMomentum;
	unsigned int _lastTimestep;
	float _lastRefSpeed;
	int _lastDataMode;
	size_t _drawn;      /**< arrows or streamlines in the last build */

	std::vector<SWWReader::FlowSample> _samples;   /**< this timestep's wet triangles */
	bool _samplesValid;

	float _xmin, _xmax, _ymin, _ymax;   /**< mesh extent, model units */

	// the view as last reported, and as last built for
	float _focusX, _focusY, _upp, _half;
	float _builtFocusX, _builtFocusY, _builtUpp, _builtHalf;
};

#endif // FLOWOVERLAY_H
