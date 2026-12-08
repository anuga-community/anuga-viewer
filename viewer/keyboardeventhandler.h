/*
    SWWViewer

    An OpenSceneGraph viewer for ANUGA .sww files.
    Copyright (C) 2004, 2009 Geoscience Australia
*/

#ifndef KEYBOARDEVENTHANDLER_H
#define KEYBOARDEVENTHANDLER_H

#include <project.h>
#include <osgGA/GUIEventHandler>
#include <osgViewer/Viewer>

/**
 * Handles all keyboard events input by the user.
 */
class KeyboardEventHandler : public osgGA::GUIEventHandler 
{
public:

public:
    KeyboardEventHandler( int nTimesteps, float tps);
    virtual bool handle(const osgGA::GUIEventAdapter& ea, osgGA::GUIActionAdapter&);
    /* virtual void accept(osgGA::GUIEventHandlerVisitor&) {} */
    virtual bool isPaused(){return _paused;}
    virtual void setPaused(bool value){_paused = value;}
	virtual WireframeMode getWireframeMode()	{	return _wireframeMode;	}
	virtual ColorMode getColorMode()			{	return _colorMode;		}
    virtual bool toggleCulling();
    virtual bool toggleRecording();
	virtual GridMode getGridMode()	{	return _gridMode;	}
    virtual bool togglePlayback();
    virtual bool toggleSave();
	virtual int  scaleNudge() { int v = _scalenudge; _scalenudge = 0; return v; }
	virtual int  minNudge()   { int v = _minNudge;   _minNudge   = 0; return v; }
	virtual int  rangeNudge() { int v = _rangeNudge; _rangeNudge = 0; return v; }
	virtual int  zScaleNudge() { int v = _zNudge; _zNudge = 0; return v; }
	virtual int  wetDepthNudge() { int v = _wetdepthNudge; _wetdepthNudge = 0; return v; }
	virtual int  getPanX() { int v = _panX; _panX = 0; return v; }
	virtual int  getPanY() { int v = _panY; _panY = 0; return v; }
	virtual bool toggleTexture() { bool v = _toggleTexture; _toggleTexture = false; return v; }
	virtual bool toggleCentroid() { bool v = _toggleCentroid; _toggleCentroid = false; return v; }
	virtual bool checkToggleHelp() { bool v = _toggleHelp; _toggleHelp = false; return v; }
	virtual bool toggleTransparent() { bool v = _toggleTransparent; _toggleTransparent = false; return v; }
	virtual bool checkCycleFlow() { bool v = _cycleFlow; _cycleFlow = false; return v; }
	virtual int  flowDensityNudge() { int v = _flowDensityNudge; _flowDensityNudge = 0; return v; }
	virtual bool checkWriteFrame() { bool curr = _writeframe; _writeframe = false; return curr;	}
	virtual bool checkReturnOrigin() { bool curr = _return_origin; _return_origin = false; return curr;	}
	virtual bool checkMouseClicked() { bool curr = _mouseclicked; _mouseclicked = false; return curr;	}
	virtual int	 getSelectedPoly()	{ return _picked_poly;	}
	/** A Ctrl+Alt+click on the model since the last call: its point, in model coordinates. */
	virtual bool checkLinePoint(osg::Vec3& aPt) { bool v = _linePointClicked; _linePointClicked = false; if (v) aPt = _linePoint; return v; }
	/** A Ctrl+Shift+click on the model since the last call: the next section point, model coordinates. */
	virtual bool checkSectionPoint(osg::Vec3& aPt) { bool v = _sectionPointClicked; _sectionPointClicked = false; if (v) aPt = _sectionPoint; return v; }
    virtual int	 getTimestep(){return (unsigned int) _timestep;}

	/**
	 * Set time in seconds
	 */
    virtual void setTime(float time);

	/**
	 * Get usage information
	 */
	static void getAppUsage(osg::ApplicationUsage& usage);

private:
	/**
	 * pick out a piece of geometry from the scene
	 * @return index of water polygon that was clicked on
	 */
	int pick(const double x, const double y, osgViewer::Viewer* viewer);

	/**
	 * Point on the water or bed under the mouse, in model coordinates
	 * (the frame the meshes are built in, before the vertical scale).
	 */
	bool pickPoint(const double x, const double y, osgViewer::Viewer* viewer, osg::Vec3& aPt);
	bool snapToMesh(const double x, const double y, osgViewer::Viewer* viewer, osg::Vec3& aPt);

private:
	float _mX;	/**< Old mouse pos */
	float _mY;	/**< Old mouse pos */
    	int _direction, _timestep, _ntimesteps;
    	float _tps;	/**< Timesteps per second. */
	float _prevtime, _tpsorig;
    bool _paused;
    bool _togglewireframe, _toggleculling;
    bool _togglerecording;
	bool _writeframe;	/**< Write the next frame out */
	bool _return_origin;
	WireframeMode _wireframeMode;	/**< Wireframe mode */
	GridMode _gridMode;
	ColorMode _colorMode;
	int _picked_poly;	/**< Which polygon was picked by the mouse. */
	bool _mouseclicked;
	bool _shift_held;	/**< Is the shift key held down. */
	bool _toggleplayback;
	bool _togglesave;
	int  _scalenudge;	/**< +1 = right endpoint up, -1 = down, 0 = no change */
	int  _minNudge;		/**< +1 = left endpoint up, -1 = down, 0 = no change (CM_STAGE only) */
	int  _rangeNudge;	/**< +1 = pan range up, -1 = pan range down (CM_STAGE only) */
	int  _zNudge;		/**< +1 = z scale up, -1 = z scale down, 0 = no change */
	int  _wetdepthNudge; /**< +1 = increase wet-depth threshold, -1 = decrease, 0 = no change */
	int  _panX;			/**< +1 = pan right, -1 = pan left, 0 = no change */
	int  _panY;			/**< +1 = pan up, -1 = pan down, 0 = no change */
	bool _toggleTexture;	/**< true = toggle landscape/colour mode */
	bool _toggleCentroid;	/**< true = toggle vertex/centroid data source */
	bool _toggleHelp;		/**< true = toggle help panel */
	bool _toggleTransparent;	/**< true = toggle transparent background */
	bool _cycleFlow;		/**< true = cycle velocity arrows / streamlines / off */
	int  _flowDensityNudge;	/**< +1 = denser arrows/streamlines, -1 = sparser */
	bool _linePointClicked;	/**< a Ctrl+Alt+click placed a hydrograph line point */
	osg::Vec3 _linePoint;	/**< that point, model coordinates */
	bool _sectionPointClicked;	/**< a Ctrl+Shift+click placed a section point */
	osg::Vec3 _sectionPoint;	/**< that point, model coordinates */
};

#endif  // KEYBOARDEVENTHANDLER_H
