
#include <keyboardeventhandler.h>
#include <iostream>

#include <osg/MatrixTransform>
#include <cmath>

#include "anugahud.h"

extern AnugaHUD * g_hud;

KeyboardEventHandler::KeyboardEventHandler( int nTimesteps, float tps)	:
	_writeframe(false),
	_return_origin(false),
	_wireframeMode(WF_NONE),
	_gridMode(GM_NONE),
	_picked_poly(-1),
	_mouseclicked(false),
	_shift_held(false)
{
   _paused = DEF_PAUSED_START;
   _direction = 1;
   _ntimesteps = nTimesteps;
   _tps = tps;
   _tpsorig = tps;
   _timestep = 0;
   _prevtime = 0;
   _colorMode = CM_BLUE;
   _togglewireframe = false;
   _toggleculling = false;
   _togglerecording = false;
   _toggleplayback = false;
   _togglesave = false;
   _scalenudge = 0;
   _minNudge = 0;
   _rangeNudge = 0;
   _zNudge = 0;
   _wetdepthNudge = 0;
   _panX = 0;
   _panY = 0;
   _toggleTexture  = false;
   _toggleCentroid = false;
   _toggleHelp     = false;
   _toggleTransparent = false;
   _cycleFlow = false;
   _flowDensityNudge = 0;
   _linePointClicked = false;
   _sectionPointClicked = false;
}


void KeyboardEventHandler::getAppUsage(osg::ApplicationUsage& usage)
{
	// --- bindings that this class implements
    usage.addKeyboardMouseBinding("Space","Toggle surface data time stepping");
	usage.addKeyboardMouseBinding("x","Reset view to default position");
	usage.addKeyboardMouseBinding("r","Reset animation to timestep 0");
    usage.addKeyboardMouseBinding("c","Toggle steep surface triangle culling");
    usage.addKeyboardMouseBinding("g","Toggle grid");
    usage.addKeyboardMouseBinding("i","Toggle information HUD");
    usage.addKeyboardMouseBinding("u","Cycle velocity overlay: off / arrows / streamlines");
    usage.addKeyboardMouseBinding("n/N","Next / previous arrow spacing; n loops round back to the default");
	usage.addKeyboardMouseBinding("w","Cycle wireframe modes");
    usage.addKeyboardMouseBinding("1","Toggle recording.");
    usage.addKeyboardMouseBinding("2","Toggle playback of recorded information");
    usage.addKeyboardMouseBinding("3","Save recorded macro to \"movie.swm\"");
    usage.addKeyboardMouseBinding("v/V","Cycle colour mode forward/backward (stage/depth/speed/momentum/max depth/max speed/max momentum/max stage)");
    usage.addKeyboardMouseBinding("z/Z","Decrease/increase vertical (z) scale by 50%");
    usage.addKeyboardMouseBinding("a/A","Decrease/increase shallow-water transparency threshold (wetdepth)");
    usage.addKeyboardMouseBinding("[/]","Decrease/increase colour scale right endpoint");
    usage.addKeyboardMouseBinding("{/}","Decrease/increase colour scale left endpoint (stage modes)");
    usage.addKeyboardMouseBinding(",/.","Pan colour scale range left/right (stage modes)");
    usage.addKeyboardMouseBinding("t","Toggle landscape / colour mode");
    usage.addKeyboardMouseBinding("q","Toggle vertex / centroid data source (if centroid data present)");
    usage.addKeyboardMouseBinding("B","Toggle transparent background (screenshots are written as PNG with alpha)");
    usage.addKeyboardMouseBinding("Shift+arrows","Pan camera");
    usage.addKeyboardMouseBinding("Ctrl+Alt+LMB","Click two points: flow hydrograph across the line between them");
    usage.addKeyboardMouseBinding("Ctrl+Shift+LMB","Click points along a line: cross or long section of ground and water");
    usage.addKeyboardMouseBinding("Escape","Quit the application");
}


bool KeyboardEventHandler::handle(const osgGA::GUIEventAdapter& ea, osgGA::GUIActionAdapter& aa)
{
	osgViewer::Viewer* viewer = dynamic_cast<osgViewer::Viewer*>( &aa );

	if (!viewer)
	{
		return false;
	}

	switch( ea.getEventType() )
	{
		case osgGA::GUIEventAdapter::PUSH:
		case osgGA::GUIEventAdapter::MOVE:
		{
			// Record mouse location for the button press
			// and move events.
			_mX = ea.getX();
			_mY = ea.getY();
			return false;
		}

		case osgGA::GUIEventAdapter::RELEASE:
		{
			// If the mouse hasn't moved since the last button press or move event, and the shift key is held,
			// perform a pick. (Otherwise, the trackball manipulator will handle it.)
			if (_mX == ea.getX() && _mY == ea.getY())
			{
				// Ctrl+Alt+click: a point of the line a flow hydrograph is pulled across
				if ((ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_CTRL) &&
				    (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_ALT))
				{
					osg::Vec3 pt;
					if (pickPoint(ea.getXnormalized(), ea.getYnormalized(), viewer, pt))
					{
						_linePoint = pt;
						_linePointClicked = true;
					}
					return true;
				}

				// Ctrl+Shift+click: the next point of a section line
				if ((ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_CTRL) &&
				    (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_SHIFT))
				{
					osg::Vec3 pt;
					if (pickPoint(ea.getXnormalized(), ea.getYnormalized(), viewer, pt))
					{
						_sectionPoint = pt;
						_sectionPointClicked = true;
					}
					return true;
				}

				if (!_shift_held)
				{
					// always clear plot if shift not held
					_picked_poly = -1;
					_mouseclicked = true;
					return true;
				}

				_mouseclicked = true;
				_picked_poly = pick( ea.getXnormalized(), ea.getYnormalized(), viewer );
				if (_picked_poly != -1)
				{
					return true;
				}
			}
			return false;
		}

		case osgGA::GUIEventAdapter::KEYUP:
		{
			int key = ea.getKey();
			if (key == osgGA::GUIEventAdapter::KEY_Shift_L || key == osgGA::GUIEventAdapter::KEY_Shift_R)
			{
				_shift_held = false;
				return true;
			}
			return false;
		}

		case osgGA::GUIEventAdapter::KEYDOWN:
		{
			switch( ea.getKey() )
			{
				case osgGA::GUIEventAdapter::KEY_Space:
					_paused = _paused ? false : true;
					return true;

				case osgGA::GUIEventAdapter::KEY_Shift_L:
				case osgGA::GUIEventAdapter::KEY_Shift_R:
					_shift_held = true;
					return true;

				case 'r':
					_paused = DEF_PAUSED_START;
					_tps = _tpsorig;
					_timestep = 0;
					return true;

				case 'x':
					_return_origin = true;
					return true;

				case 'g':
				{
					int gm = int(_gridMode);
					gm++;
					gm %= int(GM_NUM_OF);
					_gridMode = (GridMode)gm;
					return true;
				}

				case osgGA::GUIEventAdapter::KEY_Right:
					if (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_SHIFT)
						_panX = +1;
					else if( _paused )
					   _timestep = (_timestep+1) % _ntimesteps;
					else
					   _direction = +1;
					return true;

				case osgGA::GUIEventAdapter::KEY_Left:
					if (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_SHIFT)
						_panX = -1;
					else if( _paused )
					{
					   _timestep = _timestep-1;
					   if( _timestep < 0 ) _timestep = _ntimesteps-1;
					}
					else
					   _direction = -1;
					return true;

				case osgGA::GUIEventAdapter::KEY_Up:
					if (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_SHIFT)
						_panY = +1;
					else if( !_paused )
						_tps *= 1.5;
					return true;

				case osgGA::GUIEventAdapter::KEY_Down:
					if (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_SHIFT)
						_panY = -1;
					else if( !_paused )
						_tps /= 1.5;
					return true;

				case 'v':
				case 'V':
				{
					bool backward = (ea.getModKeyMask() & osgGA::GUIEventAdapter::MODKEY_SHIFT) != 0
					             || _shift_held;
					int cm = int(_colorMode);
					if (backward)
						cm = (cm - 1 + int(CM_NUM_OF)) % int(CM_NUM_OF);
					else
						cm = (cm + 1) % int(CM_NUM_OF);
					_colorMode = (ColorMode)cm;
					return true;
				}

				case '[':
					_scalenudge = -1;
					return true;

				case ']':
					_scalenudge = +1;
					return true;

				case '{':
					_minNudge = -1;
					return true;

				case '}':
					_minNudge = +1;
					return true;

				case ',':
					_rangeNudge = -1;
					return true;

				case '.':
					_rangeNudge = +1;
					return true;

				case 'z':
					_zNudge = -1;
					return true;

				case 'Z':
					_zNudge = +1;
					return true;

				case 'a':
					_wetdepthNudge = -1;
					return true;

				case 'A':
					_wetdepthNudge = +1;
					return true;

				case 'w':
				{
					int wfm = int(_wireframeMode);
					wfm++;
					wfm %= int(WF_NUM_OF);
					_wireframeMode = (WireframeMode)wfm;

					g_hud->setWireframe(_wireframeMode);

					return true;
				}

				case 't':
					_toggleTexture = true;
					return true;

				case 'q':
					_toggleCentroid = true;
					return true;

				case 'c':
					_toggleculling = true;
					return true;

				case 'i':
					g_hud->cycleVisibility();
					return true;

				case 'h':
					_toggleHelp = true;
					return true;

				case 'B':
					_toggleTransparent = true;
					return true;

				case 'u':
					_cycleFlow = true;
					return true;

				case 'n':
					_flowDensityNudge = -1;
					return true;

				case 'N':
					_flowDensityNudge = +1;
					return true;

				case '1':
					_togglerecording = true;
					return true;

				case '2':
					_toggleplayback = true;
					return true;

				case '3':
					_togglesave = true;
					return true;

				default:
					return false;
				}
			}
		default:
			return false;
	}
	return false;
}


void KeyboardEventHandler::setTime( float time)
{
   //std::cout << "setTime: " << time << std::endl;
   //std::cout << "setTime: " << _tps << std::endl;
   if( !isPaused()  &&  time - _prevtime > 1.0/_tps )
   {
	   // If we are in freerunning mode, this code will kick in and advance the timestep automatically
      _prevtime = time;
      _timestep = _timestep + _direction;
	  if( _timestep == _ntimesteps )
	  {
	    _timestep = 0;
	  }
      else if( _timestep < 0 ) 
	  {
	    _timestep = _ntimesteps-1;
	  }
   }
}


bool KeyboardEventHandler::toggleCulling()
{
   if( _toggleculling )
   {
      _toggleculling = false;
      return true;
   }
   return false;
}


bool KeyboardEventHandler::toggleRecording()
{
   if( _togglerecording )
   {
      _togglerecording = false;
      return true;
   }
   return false;
}


bool KeyboardEventHandler::togglePlayback()
{
   if( _toggleplayback )
   {
      _toggleplayback = false;
      return true;
   }
   return false;
}


bool KeyboardEventHandler::toggleSave()
{
   if( _togglesave )
   {
      _togglesave = false;
      return true;
   }
   return false;
}


bool KeyboardEventHandler::pickPoint(const double x, const double y, osgViewer::Viewer* viewer, osg::Vec3& aPt)
{
	if (!viewer->getSceneData()) return false;
	osg::ref_ptr<osgUtil::LineSegmentIntersector> picker = new osgUtil::LineSegmentIntersector(
						osgUtil::Intersector::PROJECTION, x, y);
	osgUtil::IntersectionVisitor iv( picker.get() );
	viewer->getCamera()->accept( iv );

	// the nearest water or bed hit (not the HUD, sky or an overlay line)
	const osgUtil::LineSegmentIntersector::Intersections& hits = picker->getIntersections();
	for (osgUtil::LineSegmentIntersector::Intersections::const_iterator it = hits.begin(); it != hits.end(); ++it)
	{
		const std::string& name = it->nodePath.back()->getName();
		if (name == "watersurface" || name == "bedslope")
		{
			aPt = it->getLocalIntersectPoint();   // the geode's frame: model coordinates
			return true;
		}
	}
	// No mesh under the pointer: a click in an interior hole (or a gap in the
	// mesh) snaps to the nearest point of the mesh, i.e. the hole's edge, so a
	// line can start or end right against it.  A click outside the mesh's
	// extent (the sky) still picks nothing.
	return snapToMesh(x, y, viewer, aPt);
}


namespace
{
	// Finds the bed geode and the path to it, for its local-to-world matrix.
	class FindBed : public osg::NodeVisitor
	{
	public:
		FindBed() : osg::NodeVisitor(TRAVERSE_ALL_CHILDREN), geode(NULL) {}
		virtual void apply(osg::Geode& g)
		{
			if (!geode && g.getName() == "bedslope") { geode = &g; path = getNodePath(); }
		}
		osg::Geode* geode;
		osg::NodePath path;
	};

	// The point of triangle (a, b, c) nearest (px, py) in plan, with its height
	// interpolated on the triangle.  Returns the squared plan distance.
	double nearestOnTriangle(const osg::Vec3& a, const osg::Vec3& b, const osg::Vec3& c,
	                         double px, double py, osg::Vec3& out)
	{
		double det = (b.y() - c.y()) * (a.x() - c.x()) + (c.x() - b.x()) * (a.y() - c.y());
		if (fabs(det) > 1e-20)
		{
			double w0 = ((b.y() - c.y()) * (px - c.x()) + (c.x() - b.x()) * (py - c.y())) / det;
			double w1 = ((c.y() - a.y()) * (px - c.x()) + (a.x() - c.x()) * (py - c.y())) / det;
			double w2 = 1.0 - w0 - w1;
			if (w0 >= 0 && w1 >= 0 && w2 >= 0)
			{
				out = a * w0 + b * w1 + c * w2;
				return 0.0;
			}
		}
		double best = -1.0;
		const osg::Vec3* e[3][2] = { {&a, &b}, {&b, &c}, {&c, &a} };
		for (int k = 0; k < 3; k++)
		{
			const osg::Vec3& p = *e[k][0];
			const osg::Vec3& q = *e[k][1];
			double dx = q.x() - p.x(), dy = q.y() - p.y(), L = dx * dx + dy * dy;
			double t = L > 0 ? ((px - p.x()) * dx + (py - p.y()) * dy) / L : 0.0;
			t = t < 0 ? 0 : (t > 1 ? 1 : t);
			osg::Vec3 r = p + (q - p) * t;
			double d = (r.x() - px) * (r.x() - px) + (r.y() - py) * (r.y() - py);
			if (best < 0 || d < best) { best = d; out = r; }
		}
		return best;
	}
}


bool KeyboardEventHandler::snapToMesh(const double x, const double y, osgViewer::Viewer* viewer, osg::Vec3& aPt)
{
	FindBed fb;
	viewer->getSceneData()->accept(fb);
	if (!fb.geode || fb.geode->getNumDrawables() == 0) return false;
	osg::Geometry* geom = fb.geode->getDrawable(0)->asGeometry();
	if (!geom || geom->getNumPrimitiveSets() == 0) return false;
	const osg::Vec3Array* v = dynamic_cast<const osg::Vec3Array*>(geom->getVertexArray());
	const osg::DrawElementsUInt* idx = dynamic_cast<const osg::DrawElementsUInt*>(geom->getPrimitiveSet(0));
	if (!v || !idx || v->empty() || idx->size() < 3) return false;

	// the pointer's ray, in the bed's own frame (model coordinates)
	osg::Camera* cam = viewer->getCamera();
	osg::Matrixd toWorld = osg::computeLocalToWorld(fb.path);
	osg::Matrixd toLocal = osg::Matrixd::inverse(toWorld * cam->getViewMatrix() * cam->getProjectionMatrix());
	osg::Vec3d p0 = osg::Vec3d(x, y, -1.0) * toLocal;
	osg::Vec3d p1 = osg::Vec3d(x, y, 1.0) * toLocal;
	osg::Vec3d dir = p1 - p0;
	if (fabs(dir.z()) < 1e-12) return false;   // looking exactly sideways

	osg::BoundingBox bb;
	for (size_t i = 0; i < v->size(); i++) bb.expandBy((*v)[i]);

	// where the ray meets a level plane at the ground's height, then the
	// nearest point of the mesh to that; twice, the second time at the height
	// of the point found, so an oblique view lands on the right spot
	double zref = bb.center().z();
	osg::Vec3 best;
	for (int pass = 0; pass < 2; pass++)
	{
		double t = (zref - p0.z()) / dir.z();
		if (t < 0) return false;               // the plane is behind the camera
		double px = p0.x() + t * dir.x(), py = p0.y() + t * dir.y();
		if (px < bb.xMin() || px > bb.xMax() || py < bb.yMin() || py > bb.yMax())
			return false;                      // outside the model: the sky, not a hole
		double bestD = -1.0;
		for (size_t k = 0; k + 2 < idx->size(); k += 3)
		{
			osg::Vec3 r;
			double d = nearestOnTriangle((*v)[(*idx)[k]], (*v)[(*idx)[k+1]], (*v)[(*idx)[k+2]], px, py, r);
			if (bestD < 0 || d < bestD) { bestD = d; best = r; }
		}
		if (bestD < 0) return false;
		zref = best.z();
	}
	aPt = best;
	return true;
}


// Perform a pick operation.
int KeyboardEventHandler::pick( const double x, const double y, osgViewer::Viewer* viewer )
{
	if (!viewer->getSceneData())
	{
		// Nothing to pick.
		return -1;
	}

	osgUtil::LineSegmentIntersector* picker = new osgUtil::LineSegmentIntersector(
						osgUtil::Intersector::PROJECTION, x, y);

	osgUtil::IntersectionVisitor iv( picker );
	viewer->getCamera()->accept( iv );

	if (picker->containsIntersections())
	{
		osgUtil::LineSegmentIntersector::Intersection intersection = picker->getFirstIntersection();

		const std::string& name = intersection.nodePath.back()->getName();
		if (name == "watersurface" || name == "bedslope")
		{
			// Accept both wet (watersurface) and dry (bedslope) picks —
			// the two meshes share the same triangle indices.
			return intersection.primitiveIndex;
		}
	}

	return -1;
}